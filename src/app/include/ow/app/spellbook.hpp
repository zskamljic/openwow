#pragma once

// What the app needs to know about a spell, out of Spell.dbc and the tables it points at
// (SpellCastTimes, SpellRange, SpellIcon), plus the client's messages for the casts it refuses
// (Interface\FrameXML\GlobalStrings.lua). The session reports what the server said (ow/client/spells.hpp);
// this turns ids into names, times and rules. Loaded on first use, one spell at a time.

#include "ow/app/missile_trajectory.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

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
enum class SpellTarget : std::uint8_t {
    None,   // no unit target: the server takes the caster (mask 0)
    Enemy,  // TARGET_UNIT_TARGET_ENEMY (6)
    Friend, // TARGET_UNIT_TARGET_ALLY / _PARTY / _RAID (21, 57, 61): ourselves when the target is not friendly
    Any,    // TARGET_UNIT_TARGET_ANY (25)
};

// Spell.dbc attribute bits the rules read (Attributes is word 0, AttributesEx word 1, ...).
// Shared by all of ow::app; every bit or mask is defined here and only here (T-0179, T-0269, T-0540).
// The client function beside each new name is where the bit's use was checked.
constexpr std::uint32_t kEffectSpellSummon = 28;  // SPELL_EFFECT_SUMMON
constexpr std::uint32_t kAuraMounted = 78;        // SPELL_AURA_MOUNTED
constexpr std::uint32_t kSummonSlotCompanion = 5; // SummonProperties' slot of a companion (a critter)
constexpr std::uint32_t kAttr0Ranged = 0x00000002;
constexpr std::uint32_t kAttr0Ability = 0x00000010;      // 0x00807F10: NOT_READY -> ERR_ABILITY_COOLDOWN
constexpr std::uint32_t kAttr0TradeSkill = 0x00000020;   // 0x00542030: left out of the spellbook
constexpr std::uint32_t kAttr0Passive = 0x00000040;      // 0x0053D580, 0x00542030: passive aura/spell
constexpr std::uint32_t kAttr0DoNotDisplay = 0x00000080; // 0x00542030, 0x0074D3F0: hidden
constexpr std::uint32_t kAttr0DoNotLog = 0x00000100;     // with 0x80: 0x0074D3F0's 0x180 hides a spell from the log
constexpr std::uint32_t kAttr0HeldItemOnly = 0x00000200; // 0x0080C790: an item spell takes the wielded weapon
constexpr std::uint32_t kAttr0NotShapeshift = 0x00010000;
constexpr std::uint32_t kAttr0OnlyStealthed = 0x00020000;
constexpr std::uint32_t kAttr0CastableWhileDead = 0x00800000;
constexpr std::uint32_t kAttr0CastableWhileMounted = 0x01000000;
constexpr std::uint32_t kAttr0CooldownOnEvent = 0x02000000; // 0x00801220
constexpr std::uint32_t kAttr0CastableWhileSitting = 0x08000000;
constexpr std::uint32_t kAttr0NotInCombat = 0x10000000;
// 0x0074D3F0 and 0x00751AD0 test both bits together.
constexpr std::uint32_t kAttr0Hidden = kAttr0DoNotDisplay | kAttr0DoNotLog;
// 0x0071AD20 skips cast-speed scaling for either bit; 0x00807F10 names a NOT_READY refusal with 0x10.
constexpr std::uint32_t kAttr0AbilityOrTradeskill = kAttr0Ability | kAttr0TradeSkill;
// 0x00805D70 keeps the unscaled GCD for an ability or a ranged attack.
constexpr std::uint32_t kAttr0AbilityOrRanged = kAttr0Ability | kAttr0Ranged;
constexpr std::uint32_t kAttr0OnNextSwing = 0x00000404; // either of the two on-next-swing bits
constexpr std::uint32_t kAttr1DismissPet = 0x00000001;
constexpr std::uint32_t kAttr1Channeled = 0x00000044;       // either channel bit
constexpr std::uint32_t kAttr1HiddenOnAuraBar = 0x10000000; // 0x0053D580: aura not shown on the bar
constexpr std::uint32_t kAttr1ChannelNamed = 0x20000000;    // 0x00612090: UnitChannelInfo names the spell
constexpr std::uint32_t kAttr2CanTargetDead = 0x00000001;
constexpr std::uint32_t kAuraModShapeshift = 36;          // EffectApplyAuraName: SPELL_AURA_MOD_SHAPESHIFT
constexpr std::uint32_t kAttr2NotOnFormsBar = 0x00000002; // 0x00542030 leaves it off the forms bar
constexpr std::uint32_t kAttr2OnFormsBar = 0x00000010;    // 0x00542030 puts it there: auras, presences
// 0x00800A00 starts an auto-repeat spell with 0x20; the same bit permits moving while casting
// (docs/re/spell-rules.md).
constexpr std::uint32_t kAttr2AutoRepeat = 0x00000020;
constexpr std::uint32_t kAttr2MoveWhileCasting = kAttr2AutoRepeat;
constexpr std::uint32_t kAttr2NotRangedCooldown = 0x00020000;
constexpr std::uint32_t kAttr2NoShapeshiftNeeded = 0x00080000;
constexpr std::uint32_t kAttr3MainHand = 0x00000400;
constexpr std::uint32_t kAttr3NotRaidHelpful = 0x00004000;   // 0x0053D8A0: not helpful in the raid list
constexpr std::uint32_t kAttr3CancelOnNotReady = 0x00400000; // 0x00808200: cancel a shooting spell
constexpr std::uint32_t kAttr3OffHand = 0x01000000;
constexpr std::uint32_t kAttr3NoSpellMods = 0x20000000;
constexpr std::uint32_t kAttr4HiddenInLog = 0x00000001;      // 0x0074D3F0
constexpr std::uint32_t kAttr4PetCastByClient = 0x00000020;  // 0x005D4210: cast through the pet
constexpr std::uint32_t kAttr4NotStealable = 0x00000040;     // 0x0053D680
constexpr std::uint32_t kAttr4NoSource = 0x00002000;         // 0x00750400: no source in the log entry
constexpr std::uint32_t kAttr4NotInSpellbook = 0x00008000;   // 0x00542030
constexpr std::uint32_t kAttr4RangedAutoAttack = 0x01000000; // 0x00BE5D84: auto ranged combat spell
constexpr std::uint32_t kAttr5NoReagentWhilePrep = 0x00000002;
constexpr std::uint32_t kAttr5UsableWhileStunned = 0x00000008;
constexpr std::uint32_t kAttr5UsableWhileFeared = 0x00020000;
constexpr std::uint32_t kAttr5UsableWhileConfused = 0x00040000;
// 0x0053D580 hides the aura from its own caster with 0x08000000, from others with 0x10000000.
constexpr std::uint32_t kAttr5NotShownSelfCast = 0x08000000;
constexpr std::uint32_t kAttr5NotShownOtherCast = 0x10000000;
constexpr std::uint32_t kAttr6AuraCasterOnly = 0x00100000; // 0x0053D580: only its caster or the pet sees it
constexpr std::uint32_t kAttr6CanTargetUntargetable = 0x01000000;
constexpr std::uint32_t kAttr6NoCategoryCooldownMods = 0x80000000;
constexpr std::uint32_t kAttr7UsableWhileControlLost = 0x00100000; // the bit 0x00739650 tests with each one
constexpr std::uint32_t kAttr7Consolidate = 0x10000000;            // 0x006147C0: UnitAura's shouldConsolidate

// A TotemCategory.dbc row: a kind of tool (a skinning knife, an earth totem, a runed rod). A spell needing one is
// satisfied by carried items of the same type whose masks together cover its mask (orig: 0x007548F0 ->
// 0x007541F0, the row's +8 type and +0xC mask).
struct ToolCategory {
    std::uint32_t id = 0, type = 0, mask = 0;
};

struct SpellInfo {
    std::uint32_t id = 0;
    std::string name, rank;
    std::int32_t castTime = 0; // ms, SpellCastTimes' base, at least its minimum (Auto Shot's row 18: -1000000)
    std::uint32_t recovery = 0, categoryRecovery = 0; // ms
    std::uint32_t category = 0, categoryFlags = 0;    // SpellCategory.dbc's flags
    std::uint32_t gcdCategory = 0, gcd = 0;           // StartRecoveryCategory (133: the global cooldown), ms
    std::uint32_t dmgClass = 0;                       // DmgClass: 2 melee, 3 ranged (0x00805D70)
    float maxRange = 0.0f, maxRangeFriendly = 0.0f;   // yards
    SpellTarget target = SpellTarget::None;
    std::uint32_t schoolMask = 0;
    std::uint32_t visual = 0; // SpellVisual.dbc, the first of the two
    std::string icon;         // "Interface\\Icons\\Spell_Fire_FlameBolt"
    // A toggled spell's icon while it is on (activeIconID: a form, Stealth), and its SpellIcon path (empty without
    // one). Only a spell with the id is ever "on" (orig: 0x00802CB0 tests the id).
    std::uint32_t activeIconId = 0;
    std::string activeIcon;
    bool passive = false;
    // Auto Attack and its kind: the first effect is SPELL_EFFECT_ATTACK (78). The client does not cast
    // these, it starts or stops the melee swing (orig: Script_IsAttackSpell @ 0x00541420 tests Effect[0]).
    bool attack = false;
    // A companion or a mount: the first effect summons into SummonProperties slot 5, or applies MOUNTED (78). The
    // client keeps these in the companion lists, not the spellbook (orig: 0x008009B0).
    bool companion = false;
    // The SummonProperties slot of the first effect's EffectMiscValueB (0 without a row). The client's companion
    // checks read this one for every SUMMON effect (orig: 0x00802CB0 and 0x00802F80 read +0x1C4, not the effect's).
    std::uint32_t summonSlot = 0;

    // What the client's own checks read (spell_rules.hpp, docs/re/spell-rules.md).
    std::array<std::uint32_t, 8> attributes{}; // Attributes, AttributesEx .. AttributesEx7
    std::uint64_t stances = 0, stancesNot = 0; // bit form-1
    std::uint32_t targets = 0;                 // Spell.dbc's Targets: target_flag bits it accepts
    // A ground spell (Blizzard, Flare): its Targets ask for a source or destination location, which
    // the client's pending mask keeps (0x0080C790), so the cast waits for a click on the world
    // (docs/re/spell-rules.md "The targeting cursor"). A trajectory spell's 0x40 is cleared there: its first effect's
    // implicit target A is 89 and its SpellMissile row has flag 1; the solve finds the destination instead.
    [[nodiscard]] bool wantsLocation() const {
        constexpr std::uint32_t kTargetTrajectory = 89;
        const bool solved = implicitTargetA[0] == kTargetTrajectory && missile && missile->trajectory();
        return (targets & (solved ? 0x20u : 0x60u)) != 0;
    }
    // An item spell (a weapon oil, an enchanting recipe): its Targets ask for an item or a trade slot's item
    // (0x4010), which no unit settles, so the cast waits for a click on an item (orig: Spell_C_ResolveTargets
    // 0x0080C790; SpellCanTargetItem 0x007FDD10 tests the same bits).
    [[nodiscard]] bool wantsItem() const { return (targets & 0x4010u) != 0; }
    // SpellMissile.dbc (Spell.dbc byte 908): a row of flag 1 makes the cast carry a missile trajectory
    // (missile_trajectory.hpp). The visual's MissileAttachment (SpellVisual +0x40, -1 for none) and
    // MissileCastOffset (+0x68) move where the missile leaves the caster (0x00720BF0).
    std::optional<SpellMissile> missile;
    std::int32_t missileAttachment = -1;
    std::array<float, 3> missileCastOffset{};
    std::uint32_t targetCreatureType = 0; // bit type-1
    std::uint32_t casterAuraState = 0, targetAuraState = 0, casterAuraStateNot = 0, targetAuraStateNot = 0;
    std::uint32_t casterAuraSpell = 0, targetAuraSpell = 0, excludeCasterAuraSpell = 0, excludeTargetAuraSpell = 0;
    std::int32_t powerType = 0; // 0 mana, 1 rage, 2 focus, 3 energy, 5 runes, 6 runic power, -2 health
    std::uint32_t manaCost = 0, manaCostPerLevel = 0, manaCostPct = 0;
    std::uint32_t manaPerSecond = 0, manaPerSecondPerLevel = 0; // a channel's cost each second (0x007FF100)
    std::uint32_t baseLevel = 0;
    std::array<std::uint32_t, 3> runeCost{};        // SpellRuneCost: blood, unholy, frost runes (power type 5)
    float minRange = 0.0f, minRangeFriendly = 0.0f; // yards
    std::uint32_t rangeFlags = 0;                   // SpellRange.dbc: 1 melee, 2 ranged
    std::uint32_t preventionType = 0;               // 1: silence stops it, 2: pacify does
    std::int32_t stanceBarOrder = 0;                // the forms bar's order (orig: 0x0053C680)
    std::uint32_t interruptFlags = 0, auraInterruptFlags = 0, channelInterruptFlags = 0;
    std::array<std::uint32_t, 3> effect{}, implicitTargetA{};
    std::array<std::uint32_t, 3> implicitTargetB{}, auraName{}; // EffectImplicitTargetB, EffectApplyAuraName
    std::array<std::uint32_t, 3> triggerSpell{};                // EffectTriggerSpell: the spell a LEARN_SPELL teaches
    std::array<std::int32_t, 3> miscValue{};                    // EffectMiscValue: a DISPEL's type, a SUMMON's creature
    // EffectMiscValueB: an enchanting effect's trade-goods subclass that may take it anyway (a vellum, 0x005210D0).
    std::array<std::int32_t, 3> miscValueB{};
    // An effect's value (spell_rules.hpp effectValue): EffectBasePoints, EffectRealPointsPerLevel, and MaxLevel.
    std::array<std::int32_t, 3> basePoints{};
    std::array<float, 3> pointsPerLevel{};
    std::uint32_t maxLevel = 0;
    // An effect's area (SpellRadius.dbc through EffectRadiusIndex): yards, and yards more for each caster level.
    std::array<float, 3> radius{}, radiusPerLevel{};
    // What showing it as an aura reads (auras.hpp): SpellDispelType.dbc's id, and the aura vision the player needs
    // to see it (a bit number, 0: none).
    std::uint32_t dispel = 0, requiredAuraVision = 0;
    // What it needs carried or worn (0x008091D0, 0x008093D0; spell_rules.hpp checkItems).
    std::array<std::uint32_t, 2> totems{};                    // item ids that must be carried (not used up)
    std::array<ToolCategory, 2> toolCategories{};             // TotemCategory: a kind of tool to carry
    std::array<std::uint32_t, 8> reagents{}, reagentCounts{}; // item ids and how many of each are used up
    std::int32_t equippedItemClass = -1;                      // -1: no weapon or armour needed
    std::uint32_t equippedItemSubClassMask = 0;               // bit subclass
    std::uint32_t equippedItemInventoryTypeMask = 0;          // bit inventory type, 0: any
    std::uint32_t spellFamily = 0;                            // SpellFamilyName (3 mage, 8 rogue, ...)
    std::array<std::uint32_t, 3> spellFamilyFlags{};
};

class Spellbook {
public:
    Spellbook(const db::Database& db, const vfs::FileSystem& fs);
    ~Spellbook();
    Spellbook(const Spellbook&) = delete;
    Spellbook& operator=(const Spellbook&) = delete;
    Spellbook(Spellbook&&) = delete;
    Spellbook& operator=(Spellbook&&) = delete;

    // Null for an id Spell.dbc does not have.
    const SpellInfo* find(std::uint32_t id) const;
    // SpellCategory.dbc's flags for `category`; 0 for one it does not have.
    std::uint32_t categoryFlags(std::uint32_t category) const;
    // The client's text for a GlobalStrings key ("SPELL_FAILED_OUT_OF_RANGE"); the key itself when
    // the file does not have it.
    std::string text(std::string_view key) const;
    // `text` with its first "%s" filled in, as the client's global strings take their one argument.
    static std::string withArgument(std::string text, std::string_view argument);
    // The message the client shows for a refused cast (a SpellCastResult).
    std::string castError(std::uint8_t result) const;
    // The skill line of `spellId`'s SkillLineAbility row for a character of `race` and `cls` (orig:
    // SkillLineAbility_Find 0x00812410, through 0x0071A700); 0 for none.
    std::uint32_t skillLine(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const;
    // The rank after `spellId` for a character of `race` and `cls`: its SkillLineAbility row's SupercededBySpell
    // (orig: 0x0071A670 -> 0x00812410, rows by spell and the race/class masks); 0 for none.
    std::uint32_t nextRank(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const;
    // A SkillLineAbility row as a trade link reads it: the spell and the race and class masks (no exclusions).
    struct LinkRecipe {
        std::uint32_t spell = 0, raceMask = 0, classMask = 0;
    };
    // The recipes a trade link of `skillLine` has a bit for, in order: the run of consecutive SkillLineAbility rows
    // of that line starting at its first row, for a line whose CanLink is set; empty for any other (orig: the list
    // 0x00D3F690 that 0x00812030 builds once over the whole table, found by 0x008104A0).
    [[nodiscard]] std::vector<LinkRecipe> linkRecipes(std::uint32_t skillLine) const;
    // TotemCategory.dbc's row `id` (type and mask), or nothing; and its name, as 0x82 TOTEM_CATEGORY says it.
    [[nodiscard]] std::optional<ToolCategory> toolCategory(std::uint32_t id) const;
    [[nodiscard]] std::string toolCategoryName(std::uint32_t id) const;
    // The spellbook of a character of `race` and `cls` knowing `known`, as the client builds it (orig: 0x00542030
    // per spell, sorted by 0x0053CA70; docs/re/action-bar.md "The spellbook").
    [[nodiscard]] ui::SpellBook book(std::span<const std::uint32_t> known, std::uint8_t race, std::uint8_t cls) const;
    // The forms bar's spells of a character knowing `known`, in the bar's order (orig: the list 0x00BE8E2C that
    // 0x00542030 fills; docs/re/action-bar.md "The forms bar").
    [[nodiscard]] std::vector<std::uint32_t> forms(std::span<const std::uint32_t> known) const;

private:
    // The rows a Spell.dbc row points at, read into `info` by find(): cast time, rune cost, range, icon.
    struct Links {
        std::uint32_t castTimes = 0, runeCost = 0, range = 0, icon = 0, missile = 0;
        std::array<std::uint32_t, 3> radius{}; // EffectRadiusIndex
    };
    void readLinks(SpellInfo& info, const Links& links) const;
    // The SpellMissile row and, with one, the visual's missile attachment and cast offset.
    void readMissile(SpellInfo& info, std::uint32_t missile) const;
    // The spell's SkillLineAbility row indices (built on first use).
    [[nodiscard]] std::vector<std::uint32_t> abilityRows(std::uint32_t spellId) const;
    // The spellbook tab of `spellId`: its skill line when SkillRaceClassInfo has a row for (race, cls, skill) without
    // flag 0x80, else 0, the General tab (orig: 0x00542030 with Unit_FindSkillLineAbility and 0x00810ED0).
    [[nodiscard]] std::uint32_t tabSkill(std::uint32_t spellId, std::uint8_t race, std::uint8_t cls) const;

    const db::Database& m_db;
    std::unordered_map<std::string, std::string> m_strings;
    mutable std::unordered_map<std::uint32_t, std::optional<SpellInfo>> m_spells;
    mutable std::unordered_multimap<std::uint32_t, std::uint32_t> m_abilities; // spell -> SkillLineAbility row index
    // skill line -> its first linkable run of SkillLineAbility rows (first row index, count), built on first use.
    mutable std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> m_linkRuns;
    mutable bool m_linkRunsBuilt = false;
};

// GlobalStrings.lua is a list of `KEY = "text";` lines; this reads them without a Lua VM (the client
// runs the file, which only ever assigns string literals), undoing Lua 5.1's escapes. A data test
// checks it against running the shipped file in Lua (tests/spellbook_test.cpp).
std::unordered_map<std::string, std::string> parseGlobalStrings(std::string_view lua);

// The number in a rank's text ("Rank 12" -> 12); 0 when there is no digit (orig: 0x0053B540 reads the spell name at
// +0x224 and returns the first contiguous decimal digit run, stopping at the first non-digit after it).
[[nodiscard]] std::uint32_t spellRankNumber(std::string_view rank);

} // namespace ow::app
