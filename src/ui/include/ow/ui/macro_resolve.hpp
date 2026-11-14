#pragma once

/// @file macro_resolve.hpp
/// What a macro's lines name, as the client works it out for the macro's icon and its action slot (T-0433;
/// docs/re/action-bar.md "A macro's spell and item"): the lines it keeps (0x00565C40), the option a line's
/// "[conditions] value; value" picks (0x005F0DF0), and the item or spell the first line that applies names
/// (0x005650C0). No Lua and no world here: the caller passes the lookups.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui::macro {

/// A kept line's command (orig: the table 0x00ACE300, filled from the SLASH_* globals on first use).
enum class Command : std::uint8_t {
    Show = 1,      ///< #show, #showtooltip
    Cast = 2,      ///< SLASH_CAST, SLASH_USE
    Random = 3,    ///< SLASH_CASTRANDOM, SLASH_USERANDOM: the first of a comma list
    Sequence = 4,  ///< SLASH_CASTSEQUENCE: QueryCastSequence's answer
    Equip = 5,     ///< SLASH_EQUIP: an item only
    EquipSlot = 6, ///< SLASH_EQUIP_TO_SLOT: "<slot> <item>", an item only
};

struct Line {
    Command command = Command::Cast;
    std::string_view text; ///< what follows the command, trimmed of spaces (into the body)
};

/// A macro's body as 0x00565C40 keeps it (record +0x588 lines, +0x570, +0x574).
struct Parsed {
    std::vector<Line> lines;
    bool showTooltip = false; ///< a "#showtooltip" line
    /// Some kept line depends on the moment ("[conditions]", a cast sequence, an inventory slot number): the client
    /// works it out again each time the icon is asked for (orig: +0x574).
    bool dynamic = false;
};

/// The command a "/word" is (the SLASH_<name>1..9 globals, compared without case), nullopt for any other.
using CommandOf = std::function<std::optional<Command>(std::string_view word)>;

/// orig: 0x00565C40. Reads the body's lines in order: a "#show..." line or one of the table's slash commands with
/// something after it is kept; the rest are passed over. "none" after the command ends the reading with nothing
/// kept from that line. The reading also ends after the first kept line that is not dynamic, and after a #show line.
[[nodiscard]] Parsed parse(std::string_view body, const CommandOf& commandOf);

/// What a "[conditions]" group's test gives (orig: 0x005EF5C0 over the conditions table 0x00AD1560).
enum class Test : std::uint8_t { False, True, Unknown };
using ConditionTest = std::function<Test(std::string_view conditions)>;

/// orig: 0x005F0DF0. The option `text` picks: options split at ';', each "[a] [b] value" or a bare value; the first
/// whose groups have one that passes (or that has none) gives its value, trimmed. nullopt when none does - and when
/// a test is Unknown (ours, for conditions not evaluated: what the client picks is not known).
struct Pick {
    bool unknown = false;
    std::optional<std::string_view> value;
};
[[nodiscard]] Pick selectOption(std::string_view text, const ConditionTest& test);

/// The lookups 0x005650C0 makes.
struct Lookups {
    /// The empty conditions pass; any other is Unknown for now (T-0437: the conditions table).
    ConditionTest test;
    /// QueryCastSequence(text)'s first non-nil answer (the item, else the spell); nullopt when it fails or gives none.
    std::function<std::optional<std::string>(std::string_view sequence)> castSequence;
    /// An item by "item:N" or by name (orig: 0x00709DE0), 0 for none.
    std::function<std::uint32_t(std::string_view name)> itemByName;
    /// A spell in the spellbook by "Name" or "Name(Rank N)" (orig: 0x00540200), 0 for none.
    std::function<std::uint32_t(std::string_view name)> spellByName;
    /// The entry of the item in the player's inventory slot `slot` (bag 0, 0..38) or in bag 1..4's slot `slot`
    /// (0-based); 0 for an empty slot, nullopt for a bag that is not there or a slot past its size.
    std::function<std::optional<std::uint32_t>(int bag, int slot)> entryAt;
};

/// What the first applicable line names (orig: record +0x568 item, +0x564 spell). `spell` is 0xFFFFFFFF, as the
/// client stores it, when that line names nothing it can find.
struct Target {
    std::uint32_t item = 0;
    std::uint32_t spell = 0;
    friend bool operator==(const Target&, const Target&) = default;
};
inline constexpr std::uint32_t kNoSpell = 0xFFFFFFFF;

/// orig: 0x005650C0. The first kept line whose option applies (a line without '[' always does) names the target:
/// an inventory slot ("13", "0 3" the backpack, "1 4" a bag) or an item or spell by name (an item only for
/// /equip and /equipslot). Lines whose conditions pick nothing are passed over. The client also keeps the
/// option's unit (+0x578): conditions are not evaluated, so there is none.
[[nodiscard]] Target resolve(const Parsed& parsed, const Lookups& lookups);

} // namespace ow::ui::macro
