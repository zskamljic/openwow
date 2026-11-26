#include "ow/world/equipment.hpp"

#include "ow/world/character.hpp"

#include <algorithm>
#include <format>

namespace ow::world {

namespace {

// orig: the table at 0x009F6A00 - the layer each component slot's texture takes in each body region
// (ArmUpper .. Foot; the two face regions are never used by items), -1 = none. Higher layers are
// composited later (FUN_004ED6D0). Head and shoulders have no textures; the cape is its own texture.
constexpr std::array<std::array<int, 8>, 10> kLayers{
    {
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
    },
};
static_assert(kLayers.size() == kComponentSlots - 1, "one row per component slot but the cape");

// Item textures cover the eight body regions ArmUpper .. Foot.
constexpr std::size_t kItemRegions = 8;

// Region directory names (0x00AC4680) and gender letters (0x00AC46A0: M, F; unisex U first).
constexpr std::array<const char*, kItemRegions> kRegionDirs{
    "ArmUpperTexture",   "ArmLowerTexture", "HandTexture",     "TorsoUpperTexture",
    "TorsoLowerTexture", "LegUpperTexture", "LegLowerTexture", "FootTexture",
};

std::uint16_t value(std::uint32_t group) { return static_cast<std::uint16_t>(1 + group); }

void applyLowerBodyGeosets(GeosetSelection& g, const Dressed& d) {
    using enum GeosetGroup;
    const auto group = [&](ComponentSlot s, std::size_t i) -> std::uint32_t {
        const ItemDisplay* item = d[s];
        return item ? item->geosetGroups[i] : 0;
    };
    // A robe (chest, else legs) replaces boots, kneepads and trousers. A robe from the legs also keeps
    // component flag 0x40's extra geoset (1202) away in the client; that flag is never set (equipment.hpp).
    // A chest with kItemDisplayHidesLegs (component flag 0x20) leaves out the legs' robe, kneepads and trousers.
    const ItemDisplay* chest = d[ComponentSlot::Chest];
    const bool legsHidden = chest != nullptr && (chest->flags & kItemDisplayHidesLegs) != 0;
    const auto legs = [&](std::size_t i) { return legsHidden ? 0u : group(ComponentSlot::Legs, i); };
    bool chestRobe = false;
    bool tabard = false;
    const auto robe = [&](std::uint32_t v) {
        g[Boots] = g[Kneepads] = g[Pants] = 0;
        g[Robe] = value(v);
    };
    if (group(ComponentSlot::Chest, 2) != 0) {
        robe(group(ComponentSlot::Chest, 2));
        chestRobe = true;
    } else if (legs(2) != 0) {
        robe(legs(2));
    } else {
        if (group(ComponentSlot::Feet, 0) != 0) { // boots, and the plain kneepads
            g[Boots] = value(group(ComponentSlot::Feet, 0));
            g[Kneepads] = 1;
        } else {
            g[Kneepads] = value(legs(1)); // kneepads from the legs (1 = plain)
        }
        if (group(ComponentSlot::Tabard, 0) != 0) {
            g[Tabard] = value(group(ComponentSlot::Tabard, 0));
            tabard = true;
        }
    }
    if (!chestRobe) {
        if (!tabard && group(ComponentSlot::Shirt, 1) != 0) {
            g[Undershirt] = value(group(ComponentSlot::Shirt, 1));
        }
        if (const auto pants = legs(0); pants != 0 && (pants >= 3 || !tabard)) {
            if (pants >= 3) {
                g[Robe] = 0;
            }
            g[Pants] = value(pants);
        }
    }
}

// orig: FUN_004EFFA0 - where the layer table is overridden.
int layerFor(const Dressed& d, ComponentSlot s, BodyRegion region) {
    int layer = kLayers[std::to_underlying(s)][std::to_underlying(region)];
    const ItemDisplay* item = d[s];
    if (region == BodyRegion::ArmLower && item->geosetGroups[0] != 0) { // sleeves/gloves with a geoset on top
        if (s == ComponentSlot::Chest) {
            layer = 5;
        } else if (s == ComponentSlot::Hands) {
            layer = 6;
        }
    } else if (region == BodyRegion::LegLower) { // robes and boots with a geoset
        const ItemDisplay* chest = d[ComponentSlot::Chest];
        if (s == ComponentSlot::Chest && item->geosetGroups[2] != 0) {
            layer = 4;
        } else if (s == ComponentSlot::Legs && item->geosetGroups[2] != 0) {
            layer = ((chest != nullptr) && chest->geosetGroups[2] != 0) ? 3 : 4;
        } else if (s == ComponentSlot::Feet && item->geosetGroups[0] != 0) {
            layer = 3;
        }
    }
    return layer;
}

} // namespace

std::optional<ComponentSlot> componentSlot(EquipmentSlot slot) {
    switch (slot) {
    case EquipmentSlot::Head: return ComponentSlot::Head;
    case EquipmentSlot::Shoulders: return ComponentSlot::Shoulder;
    case EquipmentSlot::Shirt: return ComponentSlot::Shirt;
    case EquipmentSlot::Chest: return ComponentSlot::Chest;
    case EquipmentSlot::Waist: return ComponentSlot::Belt;
    case EquipmentSlot::Legs: return ComponentSlot::Legs;
    case EquipmentSlot::Feet: return ComponentSlot::Feet;
    case EquipmentSlot::Wrists: return ComponentSlot::Wrist;
    case EquipmentSlot::Hands: return ComponentSlot::Hands;
    case EquipmentSlot::Back: return ComponentSlot::Cape;
    case EquipmentSlot::Tabard: return ComponentSlot::Tabard;
    default: return std::nullopt;
    }
}

void applyEquipmentGeosets(GeosetSelection& g, const Dressed& d) {
    using enum GeosetGroup;
    const auto group = [&](ComponentSlot s, std::size_t i) -> std::uint32_t {
        const ItemDisplay* item = d[s];
        return item ? item->geosetGroups[i] : 0;
    };
    // Gloves, else the chest's sleeves.
    if (group(ComponentSlot::Hands, 0) != 0) {
        g[Gloves] = value(group(ComponentSlot::Hands, 0));
    } else if (group(ComponentSlot::Chest, 0) != 0) {
        g[Sleeves] = value(group(ComponentSlot::Chest, 0));
    }
    // The shirt's sleeves only when no other item textures the lower arm (orig: region 1, layers 1..6).
    const bool armCovered = std::ranges::any_of(
        std::array{ComponentSlot::Chest, ComponentSlot::Wrist, ComponentSlot::Hands},
        [&](ComponentSlot s) { return d[s] && !d[s]->textures[std::to_underlying(BodyRegion::ArmLower)].empty(); });
    if (!armCovered && group(ComponentSlot::Shirt, 0) != 0) {
        g[Sleeves] = value(group(ComponentSlot::Shirt, 0));
    }

    applyLowerBodyGeosets(g, d);
    if (group(ComponentSlot::Cape, 0) != 0) {
        g[Cape] = value(group(ComponentSlot::Cape, 0));
    }
    if (group(ComponentSlot::Belt, 0) != 0) {
        g[Belt] = value(group(ComponentSlot::Belt, 0));
    }
}

void applyHelmGeosets(GeosetSelection& g, const std::array<std::uint32_t, 7>& masks, std::uint8_t race) {
    const auto hides = [&](std::size_t i) { return race < 32 && (masks[i] & (1u << race)) != 0; };
    if (hides(0)) {
        g.hair = 1; // the bald scalp cap
    }
    using enum GeosetGroup;
    constexpr std::array kGroups{FacialHair1, FacialHair2, FacialHair3, Ears, FacialExtra1, FacialExtra2};
    for (std::size_t i = 0; i < kGroups.size(); ++i) {
        if (hides(i + 1)) {
            g[kGroups[i]] = 1;
        }
    }
}

std::vector<BodyLayer> equipmentBodyLayers(const Dressed& d, std::uint8_t gender) {
    struct Entry {
        int layer;
        std::size_t region;
        std::string unisex, gendered;
    };
    std::vector<Entry> entries;
    for (std::size_t s = 0; s < kLayers.size(); ++s) {
        const auto slot = static_cast<ComponentSlot>(s);
        if (d[slot] == nullptr) {
            continue;
        }
        for (std::size_t region = 0; region < kItemRegions; ++region) {
            const auto& name = d[slot]->textures[region];
            const int layer = layerFor(d, slot, static_cast<BodyRegion>(region));
            // orig: FUN_004EFFA0 drops the Foot texture under component flag 0x10.
            const bool bare = d.bareFeet && static_cast<BodyRegion>(region) == BodyRegion::Foot;
            if (name.empty() || layer < 0 || bare) {
                continue;
            }
            const auto path = [&](char suffix) {
                return std::format(R"(Item\TextureComponents\{}\{}_{}.blp)", kRegionDirs[region], name, suffix);
            };
            entries.push_back(
                {.layer = layer, .region = region, .unisex = path('U'), .gendered = path(gender == 0 ? 'M' : 'F')});
        }
    }
    // Per region the layers are drawn from low to high; regions don't overlap, so one stable sort
    // by layer gives the client's result.
    std::ranges::stable_sort(entries, {}, &Entry::layer);
    std::vector<BodyLayer> layers;
    layers.reserve(entries.size());
    for (auto& e : entries) {
        layers.push_back({
            .texture = std::move(e.unisex),
            .region = static_cast<BodyRegion>(e.region),
            .fallback = std::move(e.gendered),
        });
    }
    return layers;
}

std::string capeTexture(const Dressed& d) {
    // orig: FUN_004F21E0 - "Item\ObjectComponents\Cape\" + the record's model texture.
    const ItemDisplay* cape = d[ComponentSlot::Cape];
    if ((cape == nullptr) || cape->modelTextures[0].empty()) {
        return {};
    }
    return R"(Item\ObjectComponents\Cape\)" + cape->modelTextures[0] + ".blp";
}

std::vector<ItemModel> equipmentModels(const Dressed& d, const HeldItems& held, std::string_view racePrefix,
                                       std::uint8_t gender) {
    std::vector<ItemModel> out;
    const auto add = [&](AttachmentPoint attachment, std::string_view dir, const std::string& model,
                         const std::string& texture) {
        if (model.empty()) {
            return;
        }
        out.push_back({
            .attachment = attachment,
            .model = std::format(R"(Item\ObjectComponents\{}\{})", dir, model),
            .texture =
                texture.empty() ? std::string() : std::format(R"(Item\ObjectComponents\{}\{}.blp)", dir, texture),
        });
    };
    if (const ItemDisplay* head = d[ComponentSlot::Head]; (head != nullptr) && !head->models[0].empty()) {
        // "<name without extension>_<race prefix><M|F>.mdx" (FUN_004E7800)
        std::string_view name = head->models[0];
        if (const auto dot = name.rfind('.'); dot != std::string_view::npos) {
            name = name.substr(0, dot);
        }
        add(AttachmentPoint::Helm, "Head", std::format("{}_{}{}.mdx", name, racePrefix, gender == 0 ? 'M' : 'F'),
            head->modelTextures[0]);
    }
    if (const ItemDisplay* shoulder = d[ComponentSlot::Shoulder]) {
        add(AttachmentPoint::ShoulderLeft, "Shoulder", shoulder->models[0], shoulder->modelTextures[0]);
        add(AttachmentPoint::ShoulderRight, "Shoulder", shoulder->models[1], shoulder->modelTextures[1]);
    }
    if (held.mainHand != nullptr) {
        // orig: FUN_004EACD0 (0x004EACD0), slot 15: hand point 1, but a sheathed weapon with sheathe type 3 hangs
        // on point 0x20 (32). Sheath state 0 means fully sheathed (UNIT_FIELD_BYTES_2 byte 0; 0x0073F660,
        // 0x00736D30, 0x0072DBC0). Only this one case is reimplemented: the other sheathe types, the off hand
        // and the ranged slot are left as the character screen draws them (T-0076).
        const AttachmentPoint point = (held.sheathState == 0 && held.mainHandSheatheType == 3)
                                          ? AttachmentPoint::SheathedMainType3
                                          : AttachmentPoint::HandRight;
        add(point, "Weapon", held.mainHand->models[0], held.mainHand->modelTextures[0]);
    }
    if (held.quiver != nullptr) {
        add(AttachmentPoint::Quiver, "Quiver", held.quiver->models[0], held.quiver->modelTextures[0]);
    }
    if (held.offHand != nullptr) {
        if (held.offHandIsShield) {
            add(AttachmentPoint::Shield, "Shield", held.offHand->models[0], held.offHand->modelTextures[0]);
        } else {
            add(AttachmentPoint::HandLeft, "Weapon", held.offHand->models[0], held.offHand->modelTextures[0]);
        }
    }
    return out;
}

} // namespace ow::world
