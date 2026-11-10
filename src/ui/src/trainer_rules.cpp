/// @file trainer_rules.cpp
/// What the trainer reads of spells and skills (T-0336; docs/re/merchant.md "Trainers").

#include "trainer_rules.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"

namespace ow::ui::trainer {

namespace {

namespace uf = net::uf;
using db::schema::Spell;

std::size_t at(int i) { return static_cast<std::size_t>(i) * 4; }

} // namespace

std::optional<db::RecordView> spellRecord(const GameWorld& world, std::uint32_t id) {
    const db::Database* db = world.database();
    const auto spells = db != nullptr ? db->table<Spell>() : std::unexpected(std::string());
    return spells ? spells->get().find(id) : std::nullopt;
}

std::uint32_t effect(const db::RecordView& spell, int i) { return spell.getUInt32(Spell::kEffect0 + at(i)); }
std::uint32_t targetA(const db::RecordView& spell, int i) {
    return spell.getUInt32(Spell::kEffectImplicitTargetA0 + at(i));
}
std::uint32_t triggerSpell(const db::RecordView& spell, int i) {
    return spell.getUInt32(Spell::kEffectTriggerSpell0 + at(i));
}
std::uint32_t miscValue(const db::RecordView& spell, int i) {
    return spell.getUInt32(Spell::kEffectMiscValue0 + at(i));
}

int effectValue(const db::RecordView& spell, int i) {
    // The client's 0x008016C0 rolls between base + 1 and base + die sides; a skill step's die is 1.
    const int die = spell.getInt32(Spell::kEffectDieSides0 + at(i));
    return spell.getInt32(Spell::kEffectBasePoints0 + at(i)) + (die > 0 ? 1 : 0);
}

std::uint32_t taughtSpell(const db::RecordView& spell, std::uint32_t id) {
    for (int i = 0; i < 3; ++i) {
        if (effect(spell, i) == kEffectLearnSpell && targetA(spell, i) != kTargetPet) {
            return triggerSpell(spell, i);
        }
    }
    return id;
}

std::string_view skillLineName(const GameWorld& world, std::uint32_t id) {
    const db::Database* db = world.database();
    const auto lines = db != nullptr ? db->table<db::schema::SkillLine>() : std::unexpected(std::string());
    const auto row = lines ? lines->get().find(id) : std::nullopt;
    return row ? row->getString(db::schema::SkillLine::kDisplayName) : std::string_view();
}

std::optional<std::uint16_t> skillSlot(const object::Object& player, std::uint32_t skill) {
    for (std::uint16_t s = 0; s < kSkillSlots; ++s) {
        const auto id = player.u32(static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + (s * 3))) & 0xFFFF;
        if (id == skill) {
            return s;
        }
    }
    return std::nullopt;
}

int skillStep(const object::Object& player, std::uint16_t slot) {
    return static_cast<int>(player.u32(static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + (slot * 3))) >> 16);
}

int skillValue(const object::Object& player, std::uint16_t slot) {
    const auto base = static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + (slot * 3));
    const auto value = static_cast<int>(player.u32(static_cast<std::uint16_t>(base + 1)) & 0xFFFF);
    const auto permanent = static_cast<int>(player.u32(static_cast<std::uint16_t>(base + 2)) >> 16);
    return value != 0 ? value + permanent : 0;
}

namespace {

/// 0x00596B00's first loop: what the service teaches (or the skill steps it raises) is all known.
bool taughtKnown(const GameWorld& world, const object::Object& self, const db::RecordView& rec, std::uint32_t service) {
    int counted = 0;
    int known = 0;
    bool learns = false;
    for (int i = 0; i < 3; ++i) {
        const std::uint32_t e = effect(rec, i);
        if (e == 0) {
            continue;
        }
        if (e == kEffectSkillStep) {
            ++counted;
            const auto slot = skillSlot(self, miscValue(rec, i));
            known += slot && skillStep(self, *slot) >= effectValue(rec, i) ? 1 : 0;
            continue;
        }
        std::uint32_t spell = service;
        if (e == kEffectLearnSpell && targetA(rec, i) != kTargetPet) {
            learns = true;
            spell = triggerSpell(rec, i);
        } else if (learns) {
            continue;
        }
        ++counted;
        known += world.knowsSpell(spell, true) ? 1 : 0;
        if (spell == service) {
            break;
        }
    }
    return counted > 0 && known == counted;
}

/// The rest: a skill under the value needed, a needed spell not known, a level over ours.
bool needsUnmet(const GameWorld& world, const object::Object& self, const net::TrainerService& service) {
    if (service.skill != 0) {
        const auto slot = skillSlot(self, service.skill);
        if (slot && skillValue(self, *slot) < static_cast<int>(service.skillValue)) {
            return true;
        }
    }
    // The server's unlearned list (SMSG_SEND_UNLEARN_SPELLS 0x41E, 0x0053BE30) is not kept: AzerothCore sends it empty.
    for (const std::uint32_t ability : service.abilities) {
        if (ability != 0 && !world.knowsSpell(ability, true)) {
            return true;
        }
    }
    return service.level > 1 && static_cast<int>(self.u32(uf::UNIT_FIELD_LEVEL)) < service.level;
}

} // namespace

std::uint8_t serviceState(const GameWorld& world, const net::TrainerService& service) {
    constexpr std::uint8_t kAvailable = 0;
    constexpr std::uint8_t kUnavailable = 1;
    constexpr std::uint8_t kUsed = 2;
    const auto* self = world.objects().find(world.player());
    const auto rec = spellRecord(world, service.spell);
    if (self == nullptr || !rec) {
        return service.state; // 0x00596B00 skips a row without its spell record
    }
    if (taughtKnown(world, *self, *rec, service.spell)) {
        return kUsed;
    }
    return needsUnmet(world, *self, service) ? kUnavailable : kAvailable;
}

} // namespace ow::ui::trainer
