#include "ow/app/spell_rules.hpp"

#include "ow/client/spells.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/unit.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace ow::app {

namespace {

namespace uf = net::uf;
namespace cr = net::cast_result;
namespace uflag = net::unit_flag;

constexpr std::uint32_t kEffectTradeSkill = 47;

// UNIT_FIELD_FLAGS and UNIT_DYNAMIC_FLAGS bits.
constexpr std::uint32_t kUnitFlagImmuneToPc = uflag::ImmuneToPc;
constexpr std::uint32_t kUnitFlagSilenced = uflag::Silenced;
constexpr std::uint32_t kUnitFlagPacified = uflag::Pacified;
constexpr std::uint32_t kUnitFlagStunned = uflag::Stunned;
constexpr std::uint32_t kUnitFlagConfused = uflag::Confused;
constexpr std::uint32_t kUnitFlagFleeing = uflag::Fleeing;
constexpr std::uint32_t kUnitFlagUntargetable = uflag::NotAttackable2; // the bit 0x00809610 tests at +0xD6
constexpr std::uint32_t kUnitFlagInCombat = uflag::InCombat;
constexpr std::uint32_t kUnitFlagTaxiFlight = uflag::TaxiFlight;
constexpr std::uint32_t kDynFlagDead = 0x20;

// The client's own target-mask bits (target_flag values; 0x00809610 builds them).
constexpr std::uint32_t kMaskUnit = 0x0002, kMaskRaid = 0x0004, kMaskParty = 0x0008, kMaskEnemy = 0x0080,
                        kMaskAlly = 0x0100, kMaskCorpseEnemy = 0x0200, kMaskUnitDead = 0x0400, kMaskGameObject = 0x0800,
                        kMaskGameObjectItem = 0x4000, kMaskCorpseAlly = 0x8000;

// Range constants (floats at 0x009F987C, 0x009EBF34, 0x00A437D0, 0x00A42178).
constexpr float kMeleeExtra = 4.0f / 3.0f;
constexpr float kMinMelee = 5.0f;
constexpr float kMovingLeeway = 8.0f / 3.0f;
constexpr float kOnNextSwingRange = 100.0f;

constexpr std::int32_t kPowerHealth = -2, kPowerRunes = 5;

constexpr std::uint32_t kPreventionSilence = 1, kPreventionPacify = 2;
constexpr std::uint32_t kInterruptMovement = 0x1;    // InterruptFlags
constexpr std::uint32_t kInterruptMoveOrTurn = 0x18; // AuraInterruptFlags / ChannelInterruptFlags
constexpr std::uint32_t kTargetLocations = 0x60;     // Targets: source or destination location

bool hasAuraState(const UnitState& u, std::uint32_t state) {
    return state != 0 && state <= 32 && (u.auraState & (1u << (state - 1))) != 0;
}

bool hasAura(const UnitState& u, std::uint32_t spellId) { return std::ranges::contains(u.auras, spellId); }

// The shapeshift rules. orig: 0x0072BAC0.
std::optional<std::uint8_t> checkForm(const SpellInfo& spell, const UnitState& caster) {
    const auto formBit = caster.form != 0 ? std::uint64_t{1} << ((caster.form - 1) & 63) : 0;
    if ((spell.stancesNot & formBit) != 0) {
        return cr::NotShapeshift;
    }
    if ((spell.stances & formBit) != 0) {
        return std::nullopt;
    }
    // Shapeshifted is a form without flag 1: a warrior's stances, Stealth and Shadowform have it and count as not
    // shapeshifted (orig: 0x00721CA0), so Attributes 0x10000 (the stances themselves) is no bar in them.
    constexpr std::uint32_t kFormStance = 0x1;
    if (caster.form != 0 && (caster.formFlags & kFormStance) == 0) {
        // A form whose SpellShapeshiftForm flags have 0x400 allows only its own stance spells.
        constexpr std::uint32_t kFormNoSpells = 0x400;
        if ((spell.attributes[0] & kAttr0NotShapeshift) != 0 || (caster.formFlags & kFormNoSpells) != 0) {
            return cr::NotShapeshift;
        }
    } else if ((spell.attributes[2] & kAttr2NoShapeshiftNeeded) != 0) {
        return std::nullopt;
    }
    if (spell.stances != 0) {
        return cr::OnlyShapeshift;
    }
    return std::nullopt;
}

// The caster's own aura state and aura spell rules (0x0080B5D0 and 0x00739650 alike).
std::optional<std::uint8_t> checkCasterAuras(const SpellInfo& spell, const UnitState& caster) {
    if (spell.casterAuraState != 0 && !hasAuraState(caster, spell.casterAuraState)) {
        return cr::CasterAuraState;
    }
    if (spell.casterAuraStateNot != 0 && hasAuraState(caster, spell.casterAuraStateNot)) {
        return cr::CasterAuraState;
    }
    if (spell.casterAuraSpell != 0 && !hasAura(caster, spell.casterAuraSpell)) {
        return cr::CasterAuraState;
    }
    if (spell.excludeCasterAuraSpell != 0 && hasAura(caster, spell.excludeCasterAuraSpell)) {
        return cr::CasterAuraState;
    }
    return std::nullopt;
}

// How 0x0080B5D0 checks the target's aura rules and, only then, its relation by the first
// effect's implicit target.
std::optional<std::uint8_t> checkTargetAuras(const SpellInfo& spell, const CastTarget* target) {
    if (spell.targetAuraState == 0 && spell.targetAuraStateNot == 0 && spell.targetAuraSpell == 0 &&
        spell.excludeTargetAuraSpell == 0) {
        return std::nullopt;
    }
    if (target == nullptr) {
        if (spell.targetAuraState != 0 || spell.targetAuraSpell != 0) {
            return cr::TargetAuraState;
        }
        return std::nullopt;
    }
    const auto& u = target->unit;
    if (spell.targetAuraState != 0 && !hasAuraState(u, spell.targetAuraState)) {
        return cr::TargetAuraState;
    }
    if (spell.targetAuraStateNot != 0 && hasAuraState(u, spell.targetAuraStateNot)) {
        return cr::TargetAuraState;
    }
    if (spell.targetAuraSpell != 0 && !hasAura(u, spell.targetAuraSpell)) {
        return cr::TargetAuraState;
    }
    if (spell.excludeTargetAuraSpell != 0 && hasAura(u, spell.excludeTargetAuraSpell)) {
        return cr::TargetAuraState;
    }
    switch (spell.implicitTargetA[0]) {
    case 6:
        if (!target->canAttack) {
            return cr::BadTargets;
        }
        break;
    case 21:
        if (!target->friendly) {
            return cr::BadTargets;
        }
        break;
    case 35:
    case 57:
    case 61:
        if (!target->groupMember || !target->friendly) {
            return cr::BadTargets;
        }
        break;
    default: break;
    }
    return std::nullopt;
}

} // namespace

std::uint32_t CarriedItems::count(std::uint32_t entry) const {
    std::uint32_t n = 0;
    for (const auto& item : bags) {
        if (item.entry == entry) {
            n += item.count;
        }
    }
    return n;
}

const CarriedItems::Carried* CarriedItems::find(std::uint32_t entry) const {
    const auto it = std::ranges::find(bags, entry, &Carried::entry);
    return it != bags.end() ? &*it : nullptr;
}

namespace {

// Whether the tools carried, together, cover `need`'s mask (0x007541F0 clears the mask's bits item by item, among
// the items of the same type, and is done when none are left).
bool toolsCover(const ToolCategory& need, const std::vector<CarriedItems::Tool>& tools) {
    auto mask = need.mask;
    return std::ranges::any_of(tools, [&](const CarriedItems::Tool& tool) {
        if (tool.type != need.type) {
            return false;
        }
        mask &= ~tool.mask;
        return mask == 0;
    });
}

// Reagents, unless 0x00800D60 waives them: an arena's preparation (UNIT_FLAG_PREPARATION) for a spell with
// AttributesEx5 0x2, or our PLAYER_NO_REAGENT_COST family flags covering this spell of our class's family.
bool reagentsWaived(const SpellInfo& spell, const UnitState& caster, const CarriedItems& items) {
    if ((caster.flags & net::unit_flag::Preparation) != 0 && (spell.attributes[5] & kAttr5NoReagentWhilePrep) != 0) {
        return true;
    }
    if (spell.spellFamily == 0 || spell.spellFamily != caster.family) {
        return false;
    }
    for (std::size_t i = 0; i < items.noReagentCost.size(); ++i) {
        if ((items.noReagentCost[i] & spell.spellFamilyFlags[i]) != 0) {
            return true;
        }
    }
    return false;
}

// orig: 0x008091D0. Totems are carried, not used up.
std::optional<ItemRefusal> checkCarried(const SpellInfo& spell, const UnitState& caster, const CarriedItems& items) {
    namespace cr = net::cast_result;
    for (const auto totem : spell.totems) {
        if (totem != 0 && items.count(totem) == 0) {
            return ItemRefusal{.result = cr::Totems, .arg1 = totem};
        }
    }
    for (const auto& need : spell.toolCategories) {
        if (need.id != 0 && !toolsCover(need, items.tools)) {
            return ItemRefusal{.result = cr::TotemCategory, .arg1 = need.id};
        }
    }
    if (items.reagentsFree || reagentsWaived(spell, caster, items)) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < spell.reagents.size(); ++i) {
        const auto reagent = spell.reagents[i];
        if (reagent == 0) {
            continue;
        }
        // A reagent that casts this spell itself (its on-use spell, with charges) needs one more of it: the one
        // being used is not a reagent.
        auto need = spell.reagentCounts[i];
        if (const auto* carried = spell.id != 0 ? items.find(reagent) : nullptr) {
            need += static_cast<std::uint32_t>(std::ranges::count(carried->chargedSpells, spell.id));
        }
        if (items.count(reagent) < need) {
            return ItemRefusal{.result = cr::Reagents, .arg1 = reagent};
        }
    }
    return std::nullopt;
}

// orig: 0x006DE230. A disarmed hand holds nothing (UNIT_FLAG_DISARMED, UNIT_FLAG2_DISARM_OFFHAND/_RANGED).
std::uint32_t usableSlots(const UnitState& caster) {
    constexpr std::uint32_t kDisarmed = 0x200000;
    constexpr std::uint32_t kDisarmOffhand = 0x80;
    constexpr std::uint32_t kDisarmRanged = 0x400;
    std::uint32_t usable = 0xFFFFFFFFu;
    if ((caster.flags & kDisarmed) != 0) {
        usable &= ~(1u << kMainHandSlot);
    }
    if ((caster.flags2 & kDisarmOffhand) != 0) {
        usable &= ~(1u << kOffHandSlot);
    }
    if ((caster.flags2 & kDisarmRanged) != 0) {
        usable &= ~(1u << kRangedSlot);
    }
    return usable;
}

// The first whole item in `slots` of the class and a subclass the spell asks for.
const CarriedItems::Worn* wornFor(const SpellInfo& spell, const CarriedItems& items, std::uint32_t slots) {
    for (std::size_t slot = 0; slot < kEquipmentAndBagSlots; ++slot) {
        const auto& w = items.worn[slot];
        if ((slots & (1u << slot)) == 0 || !w.has_value() || w->broken) {
            continue;
        }
        if (w->itemClass == spell.equippedItemClass && w->subClass < 32 &&
            (spell.equippedItemSubClassMask & (1u << w->subClass)) != 0) {
            return &*w;
        }
    }
    return nullptr;
}

// orig: 0x008093D0. Nothing to wear for a spell on an item (Targets 0x10), or with no class or subclass mask.
std::optional<ItemRefusal> checkEquipped(const SpellInfo& spell, const UnitState& caster, const CarriedItems& items) {
    namespace cr = net::cast_result;
    constexpr std::uint32_t kTargetItem = 0x10;
    if ((spell.targets & kTargetItem) != 0 || spell.equippedItemClass < 0 || spell.equippedItemSubClassMask == 0) {
        return std::nullopt;
    }
    const auto attr3 = spell.attributes[3];
    const bool mainHand = (attr3 & kAttr3MainHand) != 0;
    const bool offHand = (attr3 & kAttr3OffHand) != 0;
    const std::uint32_t usable = usableSlots(caster);
    std::uint32_t slots = 0xFFFFFFFFu;
    if (mainHand) {
        slots = 1u << kMainHandSlot;
    } else if (offHand) {
        slots = 1u << kOffHandSlot;
    } else if ((spell.attributes[0] & kAttr0Ranged) != 0) {
        slots = 1u << kRangedSlot;
    }
    const auto* weapon = wornFor(spell, items, slots & usable);
    const auto wrongItem = [&](std::uint8_t result) {
        return ItemRefusal{
            .result = result,
            .arg1 = static_cast<std::uint32_t>(spell.equippedItemClass),
            .arg2 = spell.equippedItemSubClassMask,
        };
    };
    if (weapon == nullptr) {
        if (mainHand) {
            return wrongItem(cr::EquippedItemClassMainHand);
        }
        return wrongItem(offHand ? cr::EquippedItemClassOffHand : cr::EquippedItemClass);
    }
    // Both hand flags: the off hand must hold one too.
    if (mainHand && offHand && wornFor(spell, items, (1u << kOffHandSlot) & usable) == nullptr) {
        return wrongItem(cr::EquippedItemClassOffHand);
    }
    // A weapon that fires ammo: the ammo slot names a projectile of its type, and one is carried (0x007FFD60 looks
    // for class 6 PROJECTILE, the subclass, the entry).
    if (weapon->ammoType != 0) {
        constexpr std::int32_t kProjectile = 6;
        const auto* ammo = items.ammo != 0 ? items.find(items.ammo) : nullptr;
        if (ammo == nullptr || ammo->itemClass != kProjectile || ammo->subClass != weapon->ammoType) {
            return ItemRefusal{.result = cr::NeedAmmo, .arg1 = weapon->ammoType};
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<ItemRefusal> checkItems(const SpellInfo& spell, const UnitState& caster, const CarriedItems& items) {
    if (auto refusal = checkCarried(spell, caster, items)) {
        return refusal;
    }
    return checkEquipped(spell, caster, items);
}

namespace {

// carriedItems()'s reading of one item: its class and subclass, the tool it is, a bag item or a worn one.
struct CarriedReader {
    using Stats = core::FunctionRef<const net::ItemStats*(std::uint32_t)>;
    using Tool = core::FunctionRef<std::optional<ToolCategory>(std::uint32_t)>;

    const db::DbcStore<db::schema::Item>* itemTable;
    Stats stats;
    Tool tool;
    CarriedItems& out;

    CarriedReader(const db::DbcStore<db::schema::Item>* table, Stats readStats, Tool readTool, CarriedItems& result)
        : itemTable(table), stats(readStats), tool(readTool), out(result) {}

    using Kind = std::pair<std::int32_t, std::uint32_t>;

    [[nodiscard]] const net::ItemStats* statsOf(std::uint32_t entry) const { return stats(entry); }
    // An item's class and subclass: Item.dbc's, else the item query's (an item newer than the client's data).
    [[nodiscard]] std::optional<Kind> kind(std::uint32_t entry, const net::ItemStats* s) const {
        if (const auto row = itemTable != nullptr ? itemTable->find(entry) : std::nullopt) {
            return Kind{static_cast<std::int32_t>(row->getUInt32(db::schema::Item::kClass)),
                        row->getUInt32(db::schema::Item::kSubclass)};
        }
        if (s != nullptr) {
            return Kind{static_cast<std::int32_t>(s->itemClass), s->subClass};
        }
        return std::nullopt;
    }
    void addTool(const net::ItemStats* s) const {
        if (s == nullptr || s->totemCategory == 0) {
            return;
        }
        if (const auto t = tool(s->totemCategory)) {
            out.tools.push_back({.type = t->type, .mask = t->mask});
        }
    }
    void carry(const object::Object& item) const {
        namespace uf = net::uf;
        const auto entry = item.u32(uf::OBJECT_FIELD_ENTRY);
        const auto* s = statsOf(entry);
        CarriedItems::Carried c{.entry = entry, .count = std::max(item.u32(uf::ITEM_FIELD_STACK_COUNT), 1u)};
        if (const auto k = kind(entry, s)) {
            std::tie(c.itemClass, c.subClass) = *k;
        }
        if (s != nullptr) {
            for (std::size_t i = 0; i < c.chargedSpells.size(); ++i) {
                if (s->spells[i].charges != 0) {
                    c.chargedSpells[i] = s->spells[i].id;
                }
            }
        }
        addTool(s);
        out.bags.push_back(c);
    }
    void wear(std::size_t slot, const object::Object& item) const {
        namespace uf = net::uf;
        const auto entry = item.u32(uf::OBJECT_FIELD_ENTRY);
        const auto* s = statsOf(entry);
        addTool(s); // a worn tool counts too (a weapon that is also a mining pick)
        const auto k = kind(entry, s);
        if (!k) {
            return; // unknown until the item query answers
        }
        out.worn[slot] = CarriedItems::Worn{
            .itemClass = k->first,
            .subClass = k->second,
            .broken = item.u32(uf::ITEM_FIELD_MAXDURABILITY) > 0 && item.u32(uf::ITEM_FIELD_DURABILITY) == 0,
            .ammoType = s != nullptr ? s->ammoType : 0,
        };
    }
};

} // namespace

CarriedItems carriedItems(const object::ObjectManager& objects, std::uint64_t self,
                          const db::DbcStore<db::schema::Item>* itemTable,
                          core::FunctionRef<const net::ItemStats*(std::uint32_t)> stats,
                          core::FunctionRef<std::optional<ToolCategory>(std::uint32_t)> tool) {
    namespace uf = net::uf;
    CarriedItems out;
    const auto* me = objects.find(self);
    if (me == nullptr) {
        return out;
    }
    const CarriedReader reader(itemTable, stats, tool, out);
    for (std::size_t slot = 0; slot < kFirstBagSlot; ++slot) {
        const auto guid = inventorySlotGuid(*me, slot);
        if (const auto* item = guid != 0 ? objects.find(guid) : nullptr) {
            reader.wear(slot, *item);
        }
    }
    (void)walkCarried(objects, *me, [&](const net::ItemPlace&, const object::Object& item) {
        reader.carry(item);
        return false;
    });
    for (std::size_t i = 0; i < out.noReagentCost.size(); ++i) {
        out.noReagentCost[i] = me->u32(static_cast<std::uint16_t>(uf::PLAYER_NO_REAGENT_COST_1 + i));
    }
    out.ammo = me->u32(uf::PLAYER_AMMO_ID);
    return out;
}

std::uint64_t inventorySlotGuid(const object::Object& player, std::size_t slot) {
    return player.u64(static_cast<std::uint16_t>(net::uf::PLAYER_FIELD_INV_SLOT_HEAD + 2 * slot));
}

std::optional<net::ItemPlace>
walkCarried(const object::ObjectManager& objects, const object::Object& player,
            core::FunctionRef<bool(const net::ItemPlace& place, const object::Object& item)> visit) {
    namespace uf = net::uf;
    const auto at = [&](std::uint8_t bag, std::size_t slot, std::uint64_t guid) -> std::optional<net::ItemPlace> {
        const auto* item = guid != 0 ? objects.find(guid) : nullptr;
        const net::ItemPlace place{.bag = bag, .slot = static_cast<std::uint8_t>(slot), .guid = guid};
        return item != nullptr && visit(place, *item) ? std::optional{place} : std::nullopt;
    };
    for (std::size_t bagSlot = kFirstBagSlot; bagSlot < kEquipmentAndBagSlots; ++bagSlot) {
        const auto bagGuid = inventorySlotGuid(player, bagSlot);
        const auto* bag = bagGuid != 0 ? objects.find(bagGuid) : nullptr;
        if (bag == nullptr) {
            continue;
        }
        const auto n = std::min<std::size_t>(bag->u32(uf::CONTAINER_FIELD_NUM_SLOTS), kMaxBagSlots);
        for (std::size_t i = 0; i < n; ++i) {
            const auto guid = bag->u64(static_cast<std::uint16_t>(uf::CONTAINER_FIELD_SLOT_1 + 2 * i));
            if (auto found = at(static_cast<std::uint8_t>(bagSlot), i, guid)) {
                return found;
            }
        }
    }
    for (std::size_t i = 0; i < kBackpackSlots; ++i) {
        const auto guid = player.u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_PACK_SLOT_1 + 2 * i));
        if (auto found = at(kPlayerBag, kFirstBackpackSlot + i, guid)) {
            return found;
        }
    }
    return std::nullopt;
}

std::optional<net::ItemPlace> findItem(const object::ObjectManager& objects, std::uint64_t self, std::uint32_t entry,
                                       bool worn) {
    namespace uf = net::uf;
    const auto* me = objects.find(self);
    if (me == nullptr || entry == 0) {
        return std::nullopt;
    }
    if (worn) {
        for (std::size_t slot = 0; slot < kFirstBagSlot; ++slot) {
            const auto guid = inventorySlotGuid(*me, slot);
            const auto* item = guid != 0 ? objects.find(guid) : nullptr;
            if (item != nullptr && item->u32(uf::OBJECT_FIELD_ENTRY) == entry) {
                return net::ItemPlace{.bag = kPlayerBag, .slot = static_cast<std::uint8_t>(slot), .guid = guid};
            }
        }
    }
    return walkCarried(objects, *me, [&](const net::ItemPlace&, const object::Object& item) {
        return item.u32(uf::OBJECT_FIELD_ENTRY) == entry;
    });
}

std::uint32_t carriedCount(const object::ObjectManager& objects, std::uint64_t self, std::uint32_t entry) {
    namespace uf = net::uf;
    const auto* me = objects.find(self);
    if (me == nullptr || entry == 0) {
        return 0;
    }
    std::uint32_t n = 0;
    (void)walkCarried(objects, *me, [&](const net::ItemPlace&, const object::Object& item) {
        if (item.u32(uf::OBJECT_FIELD_ENTRY) == entry) {
            n += std::max(item.u32(uf::ITEM_FIELD_STACK_COUNT), 1u);
        }
        return false;
    });
    return n;
}

namespace {

std::uint32_t spellWithTrigger(const net::ItemStats& item, std::uint32_t trigger) {
    const auto* const it = std::ranges::find_if(
        item.spells, [&](const net::ItemStats::Spell& s) { return s.id != 0 && s.trigger == trigger; });
    return it != item.spells.end() ? it->id : 0;
}

} // namespace

std::uint32_t useSpell(const net::ItemStats& item) {
    constexpr std::uint32_t kOnUse = 0;
    return spellWithTrigger(item, kOnUse);
}

// orig: Item_GetEnchantUseSpell @ 0x00706EC0 and the fallback of Item_GetUseSpell @ 0x00707C60. The object's
// enchantment array starts at ITEM_FIELD_ENCHANTMENT_1_1, three update fields per slot; the DBC row's three
// Effect/EffectArg pairs decide which slot carries the use spell.
std::uint32_t useSpell(const net::ItemStats& item, const object::Object* object,
                       const db::DbcStore<db::schema::SpellItemEnchantment>* enchantments) {
    if (const auto spell = useSpell(item); spell != 0) {
        return spell;
    }
    if (object == nullptr || enchantments == nullptr) {
        return 0;
    }
    using S = db::schema::SpellItemEnchantment;
    constexpr std::uint32_t kEffectUseSpell = 7;
    constexpr std::uint32_t kEnchantSlots = 12;
    constexpr std::uint32_t kEffects = 3;
    for (std::uint32_t slot = 0; slot < kEnchantSlots; ++slot) {
        const auto id = object->u32(static_cast<std::uint16_t>(uf::ITEM_FIELD_ENCHANTMENT_1_1 + 3 * slot));
        if (id == 0) {
            continue;
        }
        const auto row = enchantments->find(id);
        if (!row) {
            continue;
        }
        for (std::uint32_t effect = 0; effect < kEffects; ++effect) {
            if (row->getUInt32(S::kEffect0 + effect * 4) != kEffectUseSpell) {
                continue;
            }
            const auto spell = row->getUInt32(S::kEffectArg0 + effect * 4);
            if (spell != 0) {
                return spell;
            }
        }
    }
    return 0;
}

std::uint32_t learnedSpell(const net::ItemStats& item) {
    constexpr std::uint32_t kLearnSpellId = 6;
    return spellWithTrigger(item, kLearnSpellId);
}

UnitState unitState(const object::Object& o) {
    UnitState u;
    u.player = o.type() == net::ObjectTypeId::Player;
    u.health = static_cast<std::int32_t>(o.u32(uf::UNIT_FIELD_HEALTH));
    u.dead = u.health <= 0;
    for (std::size_t p = 0; p < u.power.size(); ++p) {
        u.power[p] = static_cast<std::int32_t>(o.u32(static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER1 + p)));
    }
    u.baseMana = static_cast<std::int32_t>(o.u32(uf::UNIT_FIELD_BASE_MANA));
    u.baseHealth = static_cast<std::int32_t>(o.u32(uf::UNIT_FIELD_BASE_HEALTH));
    u.level = o.u32(uf::UNIT_FIELD_LEVEL);
    u.flags = o.u32(uf::UNIT_FIELD_FLAGS);
    u.flags2 = o.u32(uf::UNIT_FIELD_FLAGS_2);
    u.dynamicFlags = o.u32(uf::UNIT_DYNAMIC_FLAGS);
    u.auraState = o.u32(uf::UNIT_FIELD_AURASTATE);
    u.form = o.byte(uf::UNIT_FIELD_BYTES_2, 3);
    u.stealthed = object::isCreeping(o);
    u.standState = o.byte(uf::UNIT_FIELD_BYTES_1, 0);
    u.mounted = o.u32(uf::UNIT_FIELD_MOUNTDISPLAYID) != 0;
    u.combatReach = o.f32(uf::UNIT_FIELD_COMBATREACH);
    for (std::size_t s = 0; s < u.costModifier.size(); ++s) {
        u.costModifier[s] =
            static_cast<std::int32_t>(o.u32(static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER_COST_MODIFIER + s)));
        u.costMultiplier[s] = o.f32(static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER_COST_MULTIPLIER + s));
    }
    u.charm = o.u64(uf::UNIT_FIELD_CHARM);
    u.summon = o.u64(uf::UNIT_FIELD_SUMMON);
    u.rangedAttackTime = o.u32(uf::UNIT_FIELD_RANGEDATTACKTIME);
    u.modCastSpeed = o.f32(uf::UNIT_MOD_CAST_SPEED);
    if (u.modCastSpeed <= 0.0f) {
        u.modCastSpeed = 1.0f; // not sent yet
    }
    const auto& p = o.position();
    u.position = {p.x, p.y, p.z};
    return u;
}

std::uint32_t spellTargetMask(const SpellInfo& spell) {
    auto mask = spell.targets & 0xFFFF; // the client reads it as a u16
    for (const auto t : spell.implicitTargetA) {
        switch (t) {
        case 1: mask &= ~kMaskUnitDead; break;   // TARGET_UNIT_CASTER
        case 5: mask &= ~kMaskCorpseAlly; break; // TARGET_UNIT_PET (the pet stands in, not handled here)
        case 6:
        case 53: mask |= kMaskEnemy; break;
        case 21:
        case 45: mask |= kMaskAlly; break;
        case 23: mask |= kMaskGameObject; break;
        case 25:
        case 63:
        case 64:
        case 65:
        case 66:
        case 67:
        case 68:
        case 69:
        case 70:
        case 71:
        case 74:
        case 75: mask |= kMaskUnit; break;
        case 26: mask |= kMaskGameObjectItem; break;
        case 35: mask |= kMaskParty; break;
        case 57:
        case 61: mask |= kMaskRaid; break;
        default: break;
        }
    }
    return mask;
}

std::optional<std::pair<std::int32_t, std::int32_t>> spellModifier(const SpellInfo& spell, const UnitState& caster,
                                                                   std::uint8_t op) {
    if ((caster.modifiers == nullptr) || spell.spellFamily == 0 || spell.spellFamily != caster.family) {
        return std::nullopt;
    }
    if ((spell.attributes[3] & kAttr3NoSpellMods) != 0) {
        return std::nullopt;
    }
    std::int32_t flat = 0;
    std::int32_t pct = 0;
    for (std::size_t bit = 0; bit < net::kSpellModifierBits; ++bit) {
        if ((spell.spellFamilyFlags[bit / 32] & (1u << (bit % 32))) == 0) {
            continue;
        }
        const auto at = bit * net::kSpellModifierOps + op;
        flat += caster.modifiers->flat[at];
        pct += caster.modifiers->pct[at];
    }
    if (flat == 0 && pct == 0) {
        return std::nullopt;
    }
    return std::pair{flat, std::max(pct + 100, 0)};
}

std::int32_t modifiedValue(const SpellInfo& spell, const UnitState& caster, std::uint8_t op, std::int32_t value) {
    if (const auto mod = spellModifier(spell, caster, op)) {
        return (value + mod->first) * mod->second / 100;
    }
    return value;
}

std::uint32_t castTime(const SpellInfo& spell, const UnitState& caster) {
    return static_cast<std::uint32_t>(std::max(signedCastTime(spell, caster), 0));
}

std::int32_t signedCastTime(const SpellInfo& spell, const UnitState& caster) {
    constexpr std::int32_t kRangedExtra = 500;
    // SpellCastTimes' per-level term goes by a level from the unit's vtable (+0x13C, divided by 5, 0x007FF070);
    // only rows with a minimum of half a second or more have one, so it never makes a cast instant: the base
    // stands in for it.
    auto time = modifiedValue(spell, caster, kSpellModCastTime, spell.castTime);
    if ((spell.attributes[0] & kAttr0AbilityOrTradeskill) == 0 && (spell.attributes[3] & kAttr3NoSpellMods) == 0 &&
        time > 0 && caster.modCastSpeed != 1.0f) {
        // ROUND: the x87's default, to nearest even
        time = static_cast<std::int32_t>(std::nearbyint(static_cast<float>(time) * caster.modCastSpeed));
    }
    // A ranged attack: half a second more, all of it scaled by the ranged attack time (the weapon's delay with
    // haste) over the weapon's delay, truncated (0x0088B9C0 is the x87 float-to-int).
    if ((spell.attributes[0] & kAttr0Ranged) != 0) {
        time += kRangedExtra;
        if (caster.rangedWeaponDelay != 0 && caster.rangedAttackTime != 0) {
            time = static_cast<std::int32_t>(static_cast<double>(caster.rangedAttackTime) /
                                             static_cast<double>(caster.rangedWeaponDelay) * time);
        }
    }
    return time;
}

namespace {

std::uint32_t nonNegative(std::int32_t ms) { return static_cast<std::uint32_t>(std::max(ms, 0)); }

} // namespace

std::uint32_t recovery(const SpellInfo& spell, const UnitState& caster) {
    return nonNegative(modifiedValue(spell, caster, kSpellModCooldown, static_cast<std::int32_t>(spell.recovery)));
}

// orig: Spell_C_GetCategoryRecovery @ 0x007FEF60. SpellCategory flag 1 scales it by the main hand's delay over a
// second; a ranged attack (Attributes 0x2 without AttributesEx2 0x20000) adds the ranged attack time.
std::uint32_t categoryRecovery(const SpellInfo& spell, const UnitState& caster) {
    constexpr std::uint32_t kCategoryWeaponSpeed = 1;
    auto base = static_cast<std::int32_t>(spell.categoryRecovery);
    if ((spell.categoryFlags & kCategoryWeaponSpeed) != 0 && caster.mainHandDelay != 0) {
        base = static_cast<std::int32_t>(static_cast<std::int64_t>(caster.mainHandDelay) * base / 1000);
    }
    if ((spell.attributes[0] & kAttr0Ranged) != 0 && (spell.attributes[2] & kAttr2NotRangedCooldown) == 0) {
        base += static_cast<std::int32_t>(caster.rangedAttackTime);
    }
    if ((spell.attributes[6] & kAttr6NoCategoryCooldownMods) != 0) {
        return nonNegative(base);
    }
    return nonNegative(modifiedValue(spell, caster, kSpellModCooldown, base));
}

std::uint32_t globalCooldown(const SpellInfo& spell, const UnitState& caster) {
    return nonNegative(modifiedValue(spell, caster, kSpellModGlobalCooldown, static_cast<std::int32_t>(spell.gcd)));
}

namespace {

// The smallest cost modifier and multiplier among the spell's schools (0x005EE050, 0x005EE0B0); the multiplier as
// the client applies it, 1 + the field.
std::pair<std::int32_t, float> schoolCostScale(const SpellInfo& spell, const UnitState& caster) {
    std::optional<std::int32_t> modifier;
    std::optional<float> multiplier;
    for (std::size_t s = 0; s < caster.costModifier.size(); ++s) {
        if ((spell.schoolMask & (1u << s)) == 0) {
            continue;
        }
        modifier = std::min(modifier.value_or(caster.costModifier.at(s)), caster.costModifier.at(s));
        multiplier = std::min(multiplier.value_or(caster.costMultiplier.at(s)), caster.costMultiplier.at(s));
    }
    return {modifier.value_or(0), multiplier.value_or(0.0f) + 1.0f};
}

} // namespace

std::optional<std::uint32_t> alreadyKnown(const SpellInfo& spell, core::FunctionRef<bool(std::uint32_t)> knows,
                                          core::FunctionRef<std::uint32_t(std::uint32_t)> nextRank,
                                          std::uint32_t itemTaught) {
    constexpr std::uint32_t kEffectLearnSpell = 36;
    constexpr int kMaxRanks = 32; // a rank chain longer than any in the data: a loop in it stops here
    for (std::size_t e = 0; e < spell.effect.size(); ++e) {
        const std::uint32_t taught = spell.triggerSpell.at(e) != 0 ? spell.triggerSpell.at(e) : itemTaught;
        if (spell.effect.at(e) != kEffectLearnSpell || taught == 0) {
            continue;
        }
        if (knows(taught)) {
            return taught;
        }
        std::uint32_t rank = taught;
        for (int i = 0; i < kMaxRanks; ++i) {
            rank = nextRank(rank);
            if (rank == 0) {
                break;
            }
            if (knows(rank)) {
                return taught;
            }
        }
    }
    return std::nullopt;
}

bool hasRunes(const SpellInfo& spell, const UnitState& caster) {
    if (caster.runes == nullptr) {
        return true;
    }
    const auto [modifier, multiplier] = schoolCostScale(spell, caster);
    // ROUND: the x87's default, to nearest even
    auto pct = static_cast<std::int32_t>(std::nearbyint(multiplier * static_cast<float>(modifier + 100)));
    pct = modifiedValue(spell, caster, kSpellModCost, pct);
    if (pct == 0) {
        return true; // free
    }
    std::int32_t missing = 0;
    for (std::size_t type = 0; type < spell.runeCost.size(); ++type) {
        auto need = static_cast<std::int32_t>(spell.runeCost.at(type));
        if (need == 0) {
            continue;
        }
        if (pct > 100) {
            need = need * pct / 100;
        }
        missing += std::max(need - caster.runes->ready(static_cast<std::uint8_t>(type)), 0);
    }
    return missing <= caster.runes->ready(client::RuneState::kDeath);
}

std::int32_t powerCost(const SpellInfo& spell, const UnitState& caster) {
    // The client scales ManaCostPerLevel by a level from the unit's vtable (+0x13C, divided by 5);
    // the caster's level is what it amounts to for a player (only creature spells use it).
    const auto levels = static_cast<std::int32_t>(caster.level) - static_cast<std::int32_t>(spell.baseLevel);
    std::int32_t cost = static_cast<std::int32_t>(spell.manaCost) +
                        std::max(levels, 0) * static_cast<std::int32_t>(spell.manaCostPerLevel);
    if (spell.manaCostPct != 0) {
        // orig: 0x0071B770, the base the percentage is of.
        std::int32_t base = 0;
        switch (spell.powerType) {
        case 0: base = caster.baseMana; break;
        case 1:
        case 6: base = 1000; break;
        case 2:
        case 3: base = 100; break;
        case kPowerRunes: base = 1; break;
        case kPowerHealth: base = caster.baseHealth; break;
        default: break;
        }
        cost += base * static_cast<std::int32_t>(spell.manaCostPct) / 100;
    }
    const auto [modifier, multiplier] = schoolCostScale(spell, caster);
    const auto scaled = static_cast<float>(cost + modifier) * multiplier;
    auto rounded = static_cast<std::int32_t>(std::lround(scaled));
    // SPELLMOD_COST: (cost + flat) * pct / 100, in integers as the client does it.
    if (const auto mod = spellModifier(spell, caster, kSpellModCost)) {
        rounded = (rounded + mod->first) * mod->second / 100;
    }
    return std::max(rounded, 0);
}

std::int32_t powerCostPerSecond(const SpellInfo& spell, const UnitState& caster) {
    // The level the client's unit vtable gives (+0x13C, divided by 5) is the caster's level for a player, as in
    // powerCost.
    const auto levels = static_cast<std::int32_t>(caster.level) - static_cast<std::int32_t>(spell.baseLevel);
    std::int32_t cost = (levels * static_cast<std::int32_t>(spell.manaPerSecondPerLevel)) +
                        static_cast<std::int32_t>(spell.manaPerSecond);
    if (cost > 0) {
        if (const auto mod = spellModifier(spell, caster, kSpellModCost)) {
            cost = mod->second * cost / 100;
        }
    }
    return cost;
}

namespace {

// 0x007FE1B0's implicit targets: at an enemy, and at the caster's side.
bool harmfulTarget(std::uint32_t t) {
    switch (t) {
    case 2:
    case 6:
    case 15:
    case 16:
    case 24:
    case 28:
    case 53:
    case 54:
    case 93: return true;
    default: return false;
    }
}
bool helpfulTarget(std::uint32_t t) {
    switch (t) {
    case 3:
    case 4:
    case 5:
    case 20:
    case 21:
    case 27:
    case 29:
    case 30:
    case 31:
    case 33:
    case 34:
    case 35:
    case 45:
    case 56:
    case 57:
    case 58:
    case 59:
    case 61:
    case 62: return true;
    default: return false;
    }
}

} // namespace

int spellKind(const SpellInfo& spell) {
    constexpr int kHelpful = 1;
    constexpr int kHarmful = 2;
    constexpr std::uint32_t kTargetCaster = 1;
    constexpr std::uint32_t kAuraDummy = 4;
    if ((spell.targets & 0x100u) != 0) {
        return kHelpful;
    }
    if ((spell.targets & 0x80u) != 0) {
        return kHarmful;
    }
    for (std::size_t e = 0; e < 3; ++e) {
        if (harmfulTarget(spell.implicitTargetA[e]) || harmfulTarget(spell.implicitTargetB[e])) {
            return kHarmful;
        }
    }
    for (std::size_t e = 0; e < 3; ++e) {
        const bool notDummy = spell.auraName[e] != kAuraDummy;
        for (const std::uint32_t t : {spell.implicitTargetA[e], spell.implicitTargetB[e]}) {
            if ((t == kTargetCaster && notDummy) || helpfulTarget(t)) {
                return kHelpful;
            }
        }
    }
    return 0;
}

bool hasPower(const SpellInfo& spell, const UnitState& caster) {
    const auto cost = powerCost(spell, caster);
    if (spell.powerType == kPowerHealth) {
        return cost < caster.health;
    }
    if (spell.powerType == kPowerRunes) {
        return hasRunes(spell, caster); // orig: 0x005EE5B0
    }
    if (spell.powerType < 0 || static_cast<std::size_t>(spell.powerType) >= caster.power.size()) {
        return true;
    }
    return cost <= caster.power[static_cast<std::size_t>(spell.powerType)];
}

std::string_view noPowerError(std::int32_t powerType) {
    switch (powerType) {
    case 0: return "ERR_OUT_OF_MANA";
    case 1: return "ERR_OUT_OF_RAGE";
    case 2: return "ERR_OUT_OF_FOCUS";
    case 3: return "ERR_OUT_OF_ENERGY";
    case 4: return "ERR_NOT_HAPPY_ENOUGH";
    case kPowerRunes: return "ERR_OUT_OF_RUNES";
    case 6: return "ERR_OUT_OF_RUNIC_POWER";
    case kPowerHealth: return "ERR_OUT_OF_HEALTH";
    default: return "ERR_OUT_OF_MANA";
    }
}

std::optional<std::uint8_t> checkUsable(const SpellInfo& spell, const UnitState& caster, const CastTarget* target) {
    if (spell.effect[0] == kEffectTradeSkill) {
        return std::nullopt;
    }
    if (caster.dead && (spell.attributes[0] & kAttr0CastableWhileDead) == 0) {
        return cr::CasterDead;
    }
    if (const auto r = checkForm(spell, caster)) {
        return r;
    }
    if ((spell.attributes[0] & kAttr0OnlyStealthed) != 0 && !caster.stealthed) {
        return cr::OnlyStealthed;
    }
    if ((spell.attributes[0] & kAttr0NotInCombat) != 0 && (caster.flags & kUnitFlagInCombat) != 0) {
        return cr::AffectingCombat;
    }
    if (const auto r = checkCasterAuras(spell, caster)) {
        return r;
    }
    if (const auto r = checkTargetAuras(spell, target)) {
        return r;
    }
    if (!hasPower(spell, caster)) {
        return cr::NoPower;
    }
    return std::nullopt;
}

namespace {

// The pet rules of Spell_C_CheckCast (orig: 0x00739650, per effect): summoning, taming or charming while we have a
// charm or a summon (unless AttributesEx 0x1 dismisses it first), and an effect at our pet without one.
std::optional<std::uint8_t> checkPet(const SpellInfo& spell, const UnitState& caster) {
    constexpr std::uint32_t kEffectTameCreature = 55;
    constexpr std::uint32_t kEffectSummonPet = 56;
    constexpr std::uint32_t kAuraModPossess = 2;
    constexpr std::uint32_t kAuraModCharm = 6;
    constexpr std::uint32_t kTargetPet = 5;
    const std::uint64_t pet = caster.charm != 0 ? caster.charm : caster.summon;
    for (std::size_t e = 0; e < spell.effect.size(); ++e) {
        const bool makesPet = spell.effect.at(e) == kEffectTameCreature || spell.effect.at(e) == kEffectSummonPet ||
                              spell.auraName.at(e) == kAuraModCharm || spell.auraName.at(e) == kAuraModPossess;
        if (makesPet && pet != 0 && (spell.attributes[1] & kAttr1DismissPet) == 0) {
            return caster.charm != 0 ? cr::AlreadyHaveCharm : cr::AlreadyHaveSummon;
        }
        if ((spell.implicitTargetA.at(e) == kTargetPet || spell.implicitTargetB.at(e) == kTargetPet) && pet == 0) {
            return cr::NoPet;
        }
    }
    return std::nullopt;
}

// Lost control. The client also lets an aura the spell is immune to through (PREVENTED_BY_MECHANIC).
std::optional<std::uint8_t> checkControl(const SpellInfo& spell, const UnitState& caster) {
    const auto& attr = spell.attributes;
    const bool anyway = (attr[7] & kAttr7UsableWhileControlLost) != 0;
    if ((caster.flags & kUnitFlagStunned) != 0 && (attr[5] & kAttr5UsableWhileStunned) == 0 && !anyway) {
        return cr::Stunned;
    }
    if (spell.preventionType == kPreventionSilence && (caster.flags & kUnitFlagSilenced) != 0) {
        return cr::Silenced;
    }
    if (spell.preventionType == kPreventionPacify && (caster.flags & kUnitFlagPacified) != 0) {
        return cr::Pacified;
    }
    if ((caster.flags & kUnitFlagFleeing) != 0 && (attr[5] & kAttr5UsableWhileFeared) == 0 && !anyway) {
        return cr::Fleeing;
    }
    if ((caster.flags & kUnitFlagConfused) != 0 && (attr[5] & kAttr5UsableWhileConfused) == 0 && !anyway) {
        return cr::Confused;
    }
    return std::nullopt;
}

// Moving: a channel the movement breaks, or a cast with a cast time that movement interrupts (0x007FF180:
// a spell a modifier made instant may be cast on the move).
std::optional<std::uint8_t> checkMoving(const SpellInfo& spell, const UnitState& caster) {
    const auto& attr = spell.attributes;
    if (!caster.moving || (spell.targets & kTargetLocations) != 0) {
        return std::nullopt;
    }
    if ((attr[1] & kAttr1Channeled) != 0 && (spell.channelInterruptFlags & kInterruptMoveOrTurn) != 0) {
        return cr::Moving;
    }
    if ((spell.interruptFlags & kInterruptMovement) != 0 && (attr[2] & kAttr2MoveWhileCasting) == 0 &&
        (castTime(spell, caster) > 0 || (spell.auraInterruptFlags & kInterruptMoveOrTurn) != 0)) {
        return cr::Moving;
    }
    return std::nullopt;
}

} // namespace

std::optional<std::uint8_t> checkCast(const SpellInfo& spell, const UnitState& caster, const AutoActions& autos) {
    if (!hasPower(spell, caster)) {
        return cr::NoPower;
    }
    if (const auto pet = checkPet(spell, caster)) {
        return pet;
    }
    const auto& attr = spell.attributes;
    if (!caster.dead) {
        if (const auto control = checkControl(spell, caster)) {
            return control;
        }
    }
    // (autoDismountFlying, "0" by default, would be needed on a flying mount; flying is not tracked yet.)
    const bool onTaxi = (caster.flags & kUnitFlagTaxiFlight) != 0;
    if ((attr[0] & kAttr0CastableWhileMounted) == 0 && caster.mounted && (!autos.dismount || onTaxi)) {
        return cr::NotMounted;
    }
    if ((attr[0] & kAttr0CastableWhileSitting) == 0 && caster.standState != 0 && !autos.stand) {
        return cr::NotStanding;
    }
    if (const auto moving = checkMoving(spell, caster)) {
        return moving;
    }
    // autoUnshift forgives NOT_SHAPESHIFT (the client leaves the form first), except on a taxi and in a form whose
    // flags have 0x100 (0x0071B130). Its flying case (a second CVar) waits for flying.
    constexpr std::uint32_t kFormNoUnshift = 0x100;
    const bool unshift = autos.unshift && !onTaxi && (caster.formFlags & kFormNoUnshift) == 0;
    if (const auto r = checkForm(spell, caster); r && (*r != cr::NotShapeshift || !unshift)) {
        return r;
    }
    if ((attr[0] & kAttr0OnlyStealthed) != 0 && !caster.stealthed) {
        return cr::OnlyStealthed;
    }
    if ((attr[0] & kAttr0NotInCombat) != 0 && (caster.flags & kUnitFlagInCombat) != 0) {
        return cr::AffectingCombat;
    }
    return checkCasterAuras(spell, caster);
}

bool targetFits(const SpellInfo& spell, const CastTarget& target) {
    const auto mask = spellTargetMask(spell);
    const auto& u = target.unit;
    if ((u.flags & kUnitFlagUntargetable) != 0 && (spell.attributes[6] & kAttr6CanTargetUntargetable) == 0) {
        return false;
    }
    if (u.health < 1) {
        if ((u.dynamicFlags & kDynFlagDead) == 0 &&
            (mask & (kMaskCorpseAlly | kMaskCorpseEnemy | kMaskUnitDead)) == 0 &&
            (spell.attributes[2] & kAttr2CanTargetDead) == 0) {
            return false;
        }
    } else if ((mask & kMaskUnitDead) != 0) {
        return false;
    }
    if (((mask & kMaskParty) != 0 && target.groupMember && target.friendly) ||
        ((mask & kMaskRaid) != 0 && target.groupMember && target.friendly) ||
        ((mask & kMaskAlly) != 0 && target.friendly) || ((mask & kMaskEnemy) != 0 && target.canAttack) ||
        ((mask & kMaskUnit) != 0 && (u.flags & kUnitFlagImmuneToPc) == 0)) {
        return true;
    }
    // A dead player's corpse: Resurrection takes a friendly one, some spells an enemy one.
    if (u.health > 0 || !u.player) {
        return false;
    }
    if ((mask & kMaskCorpseAlly) != 0) {
        return target.friendly;
    }
    return (mask & kMaskCorpseEnemy) != 0 && !target.friendly;
}

RangeLimits spellRange(const SpellInfo& spell, const UnitState& caster, const CastTarget& target) {
    if ((spell.attributes[0] & kAttr0OnNextSwing) != 0) {
        return {.min = 0.0f, .max = kOnNextSwingRange};
    }
    RangeLimits r;
    const float reaches = caster.combatReach + target.unit.combatReach;
    float extra = 0.0f; // what is added to the maximum
    if ((spell.rangeFlags & 1) != 0) {
        // Melee: both reaches and a third more, at least 5 yards.
        extra = std::max(reaches + kMeleeExtra, kMinMelee);
    } else {
        const bool friendly = target.friendly;
        r.min = friendly ? spell.minRangeFriendly : spell.minRange;
        if ((spell.rangeFlags & 2) != 0) {
            r.min += std::max(reaches + kMeleeExtra, kMinMelee);
        }
        r.max = friendly ? spell.maxRangeFriendly : spell.maxRange;
        extra = reaches;
        if (r.min != 0.0f && (spell.rangeFlags & 2) == 0) {
            r.min += extra;
        }
    }
    // Both running (0x00716FA0 for each: forward, strafing or falling faster than twice the walk speed): a little
    // more, for melee or at a player.
    if (caster.runningLeeway && target.unit.runningLeeway && ((spell.rangeFlags & 1) != 0 || target.unit.player)) {
        extra += kMovingLeeway;
    }
    // A player's ranged attack: times the ranged slot's RangedModRange / 100 (0x007FF480 reads inventory slot 17).
    if ((spell.attributes[0] & kAttr0Ranged) != 0 && caster.player && caster.rangedWeaponRange.has_value()) {
        r.max *= caster.rangedWeaponRange.value_or(100.0f) * 0.01f;
    }
    // SPELLMOD_RANGE: (range + flat) * pct / 100, before the reaches.
    if (const auto mod = spellModifier(spell, caster, kSpellModRange)) {
        r.max = (r.max + static_cast<float>(mod->first)) * static_cast<float>(mod->second) * 0.01f;
    }
    r.max += extra;
    return r;
}

PlaceState placeState(const SpellInfo& spell, const UnitState& caster, const std::optional<glm::vec3>& place) {
    constexpr float kFarSq = 16.0f; // (4 * max)^2 over max^2 (0x009E8CCC)
    if (!place) {
        return PlaceState::Unable;
    }
    const auto [min, max] = spellRange(spell, caster, CastTarget{}); // a place has no reach
    const glm::vec3 d = *place - caster.position;
    const float sq = glm::dot(d, d);
    if (min * min <= sq && sq <= max * max) {
        return PlaceState::Valid;
    }
    return sq > max * max * kFarSq ? PlaceState::Far : PlaceState::Unable;
}

float spellRadius(const SpellInfo& spell, const UnitState& caster) {
    const auto level = static_cast<float>(caster.level);
    float radius =
        std::max(spell.radius[1] + level * spell.radiusPerLevel[1], spell.radius[0] + level * spell.radiusPerLevel[0]);
    if (const auto mod = spellModifier(spell, caster, kSpellModRadius)) {
        radius = (radius + static_cast<float>(mod->first)) * static_cast<float>(mod->second) * 0.01f;
    }
    return radius;
}

std::optional<PlaceCircle> placeCircle(const SpellInfo& spell, const UnitState& caster, PlaceState state) {
    constexpr float kMaxRadius = 20.0f;        // 0x009F281C
    constexpr float kNoRadius = 25.0f / 18.0f; // 0x009F98DC: 0x004F8A40 draws a radius of 0 this wide
    switch (state) {
    case PlaceState::Valid: {
        const float radius = std::min(spellRadius(spell, caster), kMaxRadius);
        return PlaceCircle{.acceptable = true, .radius = radius == 0.0f ? kNoRadius : radius};
    }
    case PlaceState::Unable: return PlaceCircle{.acceptable = false, .radius = kNoRadius};
    case PlaceState::Far: break;
    }
    return std::nullopt;
}

std::optional<std::uint8_t> checkRange(const SpellInfo& spell, const UnitState& caster, const CastTarget& target) {
    const auto [min, max] = spellRange(spell, caster, target);
    const auto d = caster.position - target.unit.position;
    const float distance2 = glm::dot(d, d);
    if (min * min > distance2) {
        return cr::TooClose;
    }
    if (max * max < distance2) {
        return cr::OutOfRange;
    }
    return std::nullopt;
}

net::SpellTargets placeTargets(const SpellInfo& spell, const glm::dvec3& place) {
    net::SpellTargets targets;
    const net::Vec3 at{
        .x = static_cast<float>(place.x),
        .y = static_cast<float>(place.y),
        .z = static_cast<float>(place.z),
    };
    if ((spell.targets & net::target_flag::SourceLocation) != 0) {
        targets.mask = net::target_flag::SourceLocation;
        targets.source = at;
    } else {
        targets.mask = net::target_flag::DestLocation;
        targets.dest = at;
    }
    return targets;
}

// orig: Spell_C_GetEffectValue @ 0x008016C0 with CGPlayer_C_GetSkillForSpell @ 0x006DC330 (docs/re/click-to-move.md
// "Skinning"); no spell modifiers.
int effectValue(const SpellInfo& spell, std::size_t e, int skill) {
    int level = skill;
    if (spell.maxLevel > 0) {
        level = std::min(level, static_cast<int>(spell.maxLevel) * 5);
    }
    level = std::max(level, 0) / 5;
    if (spell.baseLevel > 0) {
        level -= static_cast<int>(spell.baseLevel);
    }
    level = std::max(level, 0);
    const float value =
        static_cast<float>(spell.basePoints.at(e) + 1) + (spell.pointsPerLevel.at(e) * static_cast<float>(level));
    return static_cast<int>(std::lround(value));
}

// orig: g_skinSpells 0x00BE5D6C as SpellBook_AddSpell @ 0x00542030 fills it (docs/re/click-to-move.md "Skinning")
std::uint32_t skinSpell(std::span<const std::uint32_t> known, const Spellbook& book, std::uint32_t kind) {
    std::uint32_t found = 0;
    for (const std::uint32_t id : known) {
        const auto* info = book.find(id);
        if (info != nullptr && info->effect[0] == kEffectSkinning && std::cmp_equal(info->miscValue[0], kind)) {
            found = id;
        }
    }
    return found;
}

// orig: g_stuckSpell 0x00BE7D8C as SpellBook_AddSpell @ 0x00542030 fills it (docs/re/help.md)
std::uint32_t stuckSpell(std::span<const std::uint32_t> known, const Spellbook& book) {
    std::uint32_t found = 0;
    for (const std::uint32_t id : known) {
        const auto* info = book.find(id);
        if (info != nullptr && info->effect[0] == kEffectStuck) {
            found = id;
        }
    }
    return found;
}

int skinningValue(const SpellInfo& spell, int skill) {
    for (std::size_t e = 0; e < spell.effect.size(); ++e) {
        if (spell.effect[e] == kEffectSkinning) {
            return effectValue(spell, e, skill);
        }
    }
    return 0;
}

} // namespace ow::app
