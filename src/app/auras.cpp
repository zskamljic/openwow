// A unit's auras as the Lua aura functions list them (auras.hpp; docs/re/unit-auras.md).

#include "ow/app/auras.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <algorithm>
#include <expected>
#include <ranges>
#include <string>

namespace ow::app {

namespace {

namespace uf = net::uf;

constexpr std::uint32_t kEffectApplyAura = 6, kEffectSummon = 28, kEffectDispel = 38, kEffectSummonPet = 56;
constexpr std::uint32_t kEffectStealBuff = 126;
constexpr std::uint32_t kTargetSelf = 1, kTargetEnemy = 6;
// The effect bits of an aura slot's flags: effect i applied.
constexpr std::uint8_t kEffectBits = 0x07;

// An effect that spreads an aura: PERSISTENT_AREA_AURA and the APPLY_AREA_AURA_* effects (orig: 0x0076BED0).
constexpr bool areaAuraEffect(std::uint32_t effect) {
    return effect == 27 || effect == 35 || effect == 65 || effect == 119 || effect == 128 || effect == 129 ||
           effect == 143;
}

bool anyOf(const std::array<std::uint32_t, 3>& effects, bool (*test)(std::uint32_t)) {
    return std::ranges::any_of(effects, test);
}

// The player or the pet has the spell in its book (orig: the g_knownSpells bit, else 0x0053B900's walk of the
// pet's book).
bool inBooks(const AuraContext& ctx, std::uint32_t spellId) {
    return ctx.known(spellId) ||
           std::ranges::any_of(ctx.petSpells, [&](std::uint32_t s) { return (s & 0x00FFFFFFu) == spellId; });
}

const object::Object* unitOf(const AuraContext& ctx, std::uint64_t guid) {
    const auto* o = guid != 0 ? ctx.objects->find(guid) : nullptr;
    return o != nullptr && object::isUnit(*o) ? o : nullptr;
}
// Who controls the unit: UNIT_FIELD_CHARMEDBY, else UNIT_FIELD_CREATEDBY (orig: 0x004F5F20).
std::uint64_t ownerOf(const object::Object& unit) {
    const auto charmer = unit.u64(uf::UNIT_FIELD_CHARMEDBY);
    return charmer != 0 ? charmer : unit.u64(uf::UNIT_FIELD_CREATEDBY);
}
// Whom the unit controls: UNIT_FIELD_CHARM, else UNIT_FIELD_SUMMON.
std::uint64_t minionOf(const object::Object& unit) {
    const auto charm = unit.u64(uf::UNIT_FIELD_CHARM);
    return charm != 0 ? charm : unit.u64(uf::UNIT_FIELD_SUMMON);
}

bool helpful(const client::Aura& aura) { return (aura.slot.flags & net::aura_flag::Negative) == 0; }

// The slot still holds what the entry listed, with an effect applied.
const client::Aura* listed(const AuraSlots& slots, const client::AuraOrder::Entry& entry) {
    const auto it = slots.find(entry.slot);
    const bool holds =
        it != slots.end() && it->second.slot.spellId == entry.spellId && (it->second.slot.flags & kEffectBits) != 0;
    return holds ? &it->second : nullptr;
}

// Puts the aura into a list (orig: 0x00727C00): after the last entry of its own group or a group before it.
void insert(std::vector<client::AuraOrder::Entry>& list, const AuraSlots& slots, const client::Aura& aura,
            const AuraContext& ctx) {
    const bool mine = auraMine(ctx, aura);
    auto at = list.end();
    if (mine || auraOurs(ctx, aura)) {
        while (at != list.begin()) {
            const auto before = slots.find(std::prev(at)->slot);
            if (before != slots.end() && (auraMine(ctx, before->second) || (!mine && auraOurs(ctx, before->second)))) {
                break;
            }
            --at;
        }
    }
    list.insert(at, {.slot = aura.slot.slot, .spellId = aura.slot.spellId});
}

// The dispel types a steal of `type` covers: SpellDispelType's mask, or the type's own bit without one.
std::uint32_t stealMaskOf(std::uint32_t type, const db::Database* db) {
    using D = db::schema::SpellDispelType;
    if (const auto types = db != nullptr ? db->table<D>() : std::unexpected(std::string{})) {
        if (const auto row = types->get().find(type); row && row->getUInt32(D::kMask) != 0) {
            return row->getUInt32(D::kMask);
        }
    }
    return 1u << (type & 31u);
}

} // namespace

PlayerAuraLists playerAuraLists(std::span<const std::uint32_t> known,
                                core::FunctionRef<const SpellInfo*(std::uint32_t)> spell, const db::Database* db) {
    PlayerAuraLists lists;
    const auto add = [](std::vector<std::uint32_t>& list, std::uint32_t value) {
        if (std::ranges::find(list, value) == list.end()) {
            list.push_back(value);
        }
    };
    for (const std::uint32_t id : known) {
        const SpellInfo* info = spell(id);
        if (info == nullptr) {
            continue;
        }
        const auto misc0 = static_cast<std::uint32_t>(info->miscValue[0]);
        if ((info->effect[0] == kEffectSummon || info->effect[0] == kEffectSummonPet) && misc0 != 0) {
            add(lists.summons, misc0);
        }
        for (std::size_t e = 0; e < info->effect.size(); ++e) {
            if (info->effect[e] == kEffectDispel && info->implicitTargetA[e] != kTargetEnemy) {
                add(lists.dispels, static_cast<std::uint32_t>(info->miscValue[e]));
            }
        }
        if (info->effect[0] == kEffectStealBuff && info->implicitTargetA[0] == kTargetEnemy) {
            lists.stealMask = stealMaskOf(misc0, db);
        }
    }
    return lists;
}

bool auraShown(const AuraContext& ctx, const client::Aura& aura) {
    const SpellInfo* info = ctx.spell(aura.slot.spellId);
    if (info == nullptr) {
        return false;
    }
    const auto& attr = info->attributes;
    if ((attr[0] & kAttr0DoNotDisplay) != 0 || (attr[1] & kAttr1HiddenOnAuraBar) != 0) {
        return false; // hidden on the client; not shown in the aura bar
    }
    if ((attr[0] & kAttr0Passive) != 0 && !anyOf(info->effect, areaAuraEffect)) {
        return false; // a passive, unless it is an area aura
    }
    // AttributesEx5: hidden from the aura bar of its own caster, or of others, respectively.
    const bool selfCast = (aura.slot.flags & net::aura_flag::NotCaster) != 0;
    if ((attr[5] & (selfCast ? kAttr5NotShownSelfCast : kAttr5NotShownOtherCast)) != 0) {
        return false;
    }
    // AttributesEx6: only its caster sees it - the player or the pet.
    if ((attr[6] & kAttr6AuraCasterOnly) != 0 &&
        (aura.slot.caster == 0 || (aura.slot.caster != ctx.player && aura.slot.caster != ctx.pet))) {
        return false;
    }
    if (info->requiredAuraVision == 0) {
        return true;
    }
    // The player's aura vision: a bit of PLAYER_FIELD_BYTES2's top byte (orig: 0x004F72E0).
    const auto* self = ctx.objects->find(ctx.player);
    const auto bit = static_cast<std::uint8_t>(1u << ((info->requiredAuraVision - 1u) & 31u));
    return self != nullptr && (self->byte(uf::PLAYER_FIELD_BYTES2, 3) & bit) != 0;
}

bool auraForRaid(const AuraContext& ctx, const client::Aura& aura) {
    const SpellInfo* info = ctx.spell(aura.slot.spellId);
    if (info == nullptr) {
        return false;
    }
    if (!helpful(aura)) {
        return std::ranges::find(ctx.lists->dispels, info->dispel) != ctx.lists->dispels.end();
    }
    return inBooks(ctx, info->id) && (info->attributes[3] & kAttr3NotRaidHelpful) == 0 &&
           info->implicitTargetA[0] != kTargetSelf && !anyOf(info->effect, areaAuraEffect);
}

bool auraMine(const AuraContext& ctx, const client::Aura& aura) {
    const std::uint64_t caster = aura.slot.caster;
    if (ctx.player == 0 || caster == 0) {
        return false;
    }
    if (caster == ctx.player) {
        return true;
    }
    const auto* unit = unitOf(ctx, caster);
    return unit != nullptr && (minionOf(*unit) == ctx.player || ownerOf(*unit) == ctx.player);
}

bool auraOurs(const AuraContext& ctx, const client::Aura& aura) {
    if (inBooks(ctx, aura.slot.spellId)) {
        const SpellInfo* info = ctx.spell(aura.slot.spellId);
        if (info == nullptr) {
            return false;
        }
        if (anyOf(info->effect, [](std::uint32_t e) { return e == kEffectApplyAura || areaAuraEffect(e); })) {
            return true;
        }
    }
    // A creature someone owns, of a kind the player's spells summon. The client asks for the creature's cache
    // record (CGUnit_C+0x964), which a player does not have; we take any unit that is not a player.
    const auto* caster = unitOf(ctx, aura.slot.caster);
    return caster != nullptr && caster->type() == net::ObjectTypeId::Unit && ownerOf(*caster) != 0 &&
           std::ranges::find(ctx.lists->summons, caster->u32(uf::OBJECT_FIELD_ENTRY)) != ctx.lists->summons.end();
}

bool auraStealable(const AuraContext& ctx, const client::Aura& aura) {
    const SpellInfo* info = ctx.spell(aura.slot.spellId);
    if (info == nullptr || ctx.lists->stealMask == 0 || !helpful(aura) || (info->attributes[0] & kAttr0Passive) != 0) {
        return false;
    }
    for (std::size_t e = 0; e < info->effect.size(); ++e) {
        if ((aura.slot.flags & (1u << e)) != 0 && areaAuraEffect(info->effect[e])) {
            return false;
        }
    }
    // AttributesEx 0x44: channelled; AttributesEx4 0x40: cannot be stolen.
    if ((info->attributes[1] & kAttr1Channeled) != 0 || (info->attributes[4] & kAttr4NotStealable) != 0) {
        return false;
    }
    return ((1u << (info->dispel & 31u)) & ctx.lists->stealMask) != 0;
}

void sortAuras(client::AuraOrder& order, const AuraSlots& slots, const AuraContext& ctx) {
    for (auto* list : {&order.all, &order.raid}) {
        std::erase_if(*list, [&](const client::AuraOrder::Entry& e) { return listed(slots, e) == nullptr; });
    }
    for (const auto& [slot, aura] : slots | std::views::reverse) {
        if ((aura.slot.flags & kEffectBits) == 0 || !auraShown(ctx, aura)) {
            continue;
        }
        const client::AuraOrder::Entry entry{.slot = slot, .spellId = aura.slot.spellId};
        if (std::ranges::find(order.all, entry) == order.all.end()) {
            insert(order.all, slots, aura, ctx);
        }
        if (auraForRaid(ctx, aura) && std::ranges::find(order.raid, entry) == order.raid.end()) {
            insert(order.raid, slots, aura, ctx);
        }
    }
    order.sorted = true;
}

const client::Aura* findAura(client::AuraOrder& order, const AuraSlots& slots, const ui::AuraQuery& query,
                             const AuraContext& ctx) {
    using Q = ui::AuraQuery;
    const std::string_view name = query.name.value_or(std::string_view{});
    if (query.index < 0 && !query.name) {
        return nullptr;
    }
    if (!order.sorted) {
        sortAuras(order, slots, ctx);
    }
    const bool wantHelpful = (query.filter & Q::Helpful) != 0;
    int seen = 0;
    for (const auto& entry : (query.filter & Q::Raid) != 0 ? order.raid : order.all) {
        const auto it = slots.find(entry.slot);
        if (it == slots.end() || helpful(it->second) != wantHelpful) {
            continue;
        }
        const client::Aura& aura = it->second;
        if ((query.filter & Q::Player) != 0 && !auraMine(ctx, aura)) {
            continue;
        }
        // The slot's flag 0x10: the player can cancel it.
        const bool cancelable = (aura.slot.flags & net::aura_flag::Positive) != 0;
        if ((query.filter & (cancelable ? Q::NotCancelable : Q::Cancelable)) != 0) {
            continue;
        }
        if (query.index >= 0) {
            if (query.index == seen) {
                return &aura;
            }
            ++seen;
            continue;
        }
        const SpellInfo* info = ctx.spell(aura.slot.spellId);
        // 0x0076EA40 reads both as UTF-8 and upper-cases each character (a-z at 0x0076EA09) before comparing.
        if (info != nullptr && core::iequals(info->name, name) &&
            (!query.rank || core::iequals(info->rank, *query.rank))) {
            return &aura;
        }
    }
    return nullptr;
}

int findPartyAura(std::span<const std::uint32_t> spells, std::span<const std::uint8_t> flags,
                  const ui::AuraQuery& query, const AuraContext& ctx) {
    using Q = ui::AuraQuery;
    if (query.index < 0 && !query.name) {
        return -1;
    }
    const std::string_view name = query.name.value_or(std::string_view{});
    const bool wantHarmful = (query.filter & Q::Harmful) != 0;
    int seen = 0;
    for (std::size_t i = 0; i < spells.size(); ++i) {
        // The client's loop stops at the first empty slot; a flags byte beyond the pairs is not read.
        if (spells[i] == 0 || i >= flags.size()) {
            break;
        }
        client::Aura aura;
        aura.slot = {.slot = static_cast<std::uint8_t>(i), .spellId = spells[i], .flags = flags[i]};
        const bool harmful = (flags[i] & net::aura_flag::Negative) != 0;
        if (harmful != wantHarmful || !auraShown(ctx, aura)) {
            continue;
        }
        // The member-record branch checks RAID against the dispel types and raid buffs, as the unit branch
        // does, but has no PLAYER test (there is no caster in the record).
        if ((query.filter & Q::Raid) != 0 && !auraForRaid(ctx, aura)) {
            continue;
        }
        const bool cancelable = (flags[i] & net::aura_flag::Positive) != 0;
        if ((query.filter & (cancelable ? Q::NotCancelable : Q::Cancelable)) != 0) {
            continue;
        }
        if (query.index >= 0) {
            if (query.index == seen) {
                return static_cast<int>(i);
            }
            ++seen;
            continue;
        }
        const SpellInfo* info = ctx.spell(spells[i]);
        if (info != nullptr && core::iequals(info->name, name) &&
            (!query.rank || core::iequals(info->rank, *query.rank))) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace ow::app
