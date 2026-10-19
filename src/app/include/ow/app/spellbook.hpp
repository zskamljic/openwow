#pragma once

// What the app needs to know about a spell, out of Spell.dbc and the tables it points at
// (SpellCastTimes, SpellRange, SpellIcon), plus the client's messages for the casts it refuses
// (Interface\FrameXML\GlobalStrings.lua). The session reports what the server said (ow/client/spells.hpp);
// this turns ids into names, times and rules. Loaded on first use, one spell at a time.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ow::db {
class Database;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::app {

// Who a spell is cast at, from its effects' implicit targets. The client resolves this per target
// type in Spell_C (many more cases: area, cone, party, pet, ...); here a spell either wants a unit
// we target, or is cast at nothing (the caster, the area around it) - which is enough to cast a
// mage's or a priest's first spells, and is the part to replace when the client's own is read.
enum class SpellTarget {
    None,   // no unit target: the server takes the caster (mask 0)
    Enemy,  // TARGET_UNIT_TARGET_ENEMY (6)
    Friend, // TARGET_UNIT_TARGET_ALLY / _PARTY / _RAID (21, 57, 61): ourselves when the target is not friendly
    Any,    // TARGET_UNIT_TARGET_ANY (25)
};

struct SpellInfo {
    std::uint32_t id = 0;
    std::string name, rank;
    std::uint32_t castTime = 0;                       // ms, SpellCastTimes' base
    std::uint32_t recovery = 0, categoryRecovery = 0; // ms
    std::uint32_t category = 0;
    std::uint32_t gcdCategory = 0, gcd = 0;         // StartRecoveryCategory (133: the global cooldown), ms
    float maxRange = 0.0f, maxRangeFriendly = 0.0f; // yards
    SpellTarget target = SpellTarget::None;
    std::uint32_t schoolMask = 0;
    std::uint32_t visual = 0; // SpellVisual.dbc, the first of the two
    std::string icon;         // "Interface\\Icons\\Spell_Fire_FlameBolt"
    bool passive = false;
    // Auto Attack and its kind: the first effect is SPELL_EFFECT_ATTACK (78). The client does not cast
    // these, it starts or stops the melee swing (orig: Script_IsAttackSpell @ 0x00541420 tests Effect[0]).
    bool attack = false;
};

class Spellbook {
public:
    Spellbook(const db::Database& db, const vfs::FileSystem& fs);
    ~Spellbook();
    Spellbook(const Spellbook&) = delete;
    Spellbook& operator=(const Spellbook&) = delete;

    // Null for an id Spell.dbc does not have.
    const SpellInfo* find(std::uint32_t id) const;
    // The client's text for a GlobalStrings key ("SPELL_FAILED_OUT_OF_RANGE"); the key itself when
    // the file does not have it.
    std::string text(std::string_view key) const;
    // The message the client shows for a refused cast (a SpellCastResult).
    std::string castError(std::uint8_t result) const;

private:
    const db::Database& m_db;
    std::unordered_map<std::string, std::string> m_strings;
    mutable std::unordered_map<std::uint32_t, std::optional<SpellInfo>> m_spells;
};

// GlobalStrings.lua is a list of `KEY = "text";` lines; this reads them without a Lua VM (the client
// runs the file, which only ever assigns string literals), undoing Lua 5.1's escapes. A data test
// checks it against running the shipped file in Lua (tests/spellbook_test.cpp).
std::unordered_map<std::string, std::string> parseGlobalStrings(std::string_view lua);

} // namespace ow::app
