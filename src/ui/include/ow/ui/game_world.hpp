#pragma once
/// @file game_world.hpp
/// What the in-game Lua API asks of the world (T-0327): the objects, whom the player targets and points at,
/// names and how units react to each other. The app implements GameWorld over its session and targeting
/// (app/game_ui.cpp) and hands it to FrameScript::Environment::world; without one the unit functions answer
/// as the client does with no objects (docs/re/ui.md "The in-game API").
///
/// Also here, because both the Lua functions and the app's event pump use them: the client's unit tokens
/// ("player", "target", "party1pet", "targettarget", a name; orig 0x0060ABF0) and the field events it fires
/// for the units it watches (orig 0x00614190; docs/re/ui.md "Units").

#include "ow/net/loot.hpp"
#include "ow/net/query.hpp"
#include "ow/object/object_manager.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ow::ui {

/// One argument of an event: a string, or a number (orig: FrameScript_SignalEvent's "%d"/"%u" formats).
using EventArg = std::variant<std::string, double>;

class GameWorld {
public:
    GameWorld() = default;
    virtual ~GameWorld() = default;
    GameWorld(const GameWorld&) = delete;
    GameWorld& operator=(const GameWorld&) = delete;
    GameWorld(GameWorld&&) = delete;
    GameWorld& operator=(GameWorld&&) = delete;

    [[nodiscard]] virtual const object::ObjectManager& objects() const = 0;
    /// The active player's GUID; 0 before its object exists.
    [[nodiscard]] virtual std::uint64_t player() const = 0;
    /// The player's target (g_targetGuid 0x00BD07B0), focus (0x00BD07D0) and the unit under the mouse
    /// (0x00BD07A0); 0 for none.
    [[nodiscard]] virtual std::uint64_t target() const = 0;
    [[nodiscard]] virtual std::uint64_t focus() const = 0;
    [[nodiscard]] virtual std::uint64_t mouseover() const = 0;
    /// The unit's name as UnitName answers it (the name caches; asking the server the first time); empty
    /// while the answer is out.
    [[nodiscard]] virtual std::string_view name(const object::Object& unit) const = 0;
    /// How `unit` reacts to `other`, 0 (hated) to 7 (exalted); Lua's UnitReaction adds one
    /// (orig: CGUnit_C::UnitReaction 0x007251C0).
    [[nodiscard]] virtual int reaction(const object::Object& unit, const object::Object& other) const = 0;
    /// Whether `unit` may attack `other` (orig: CGUnit_C::CanAttack 0x00729740).
    [[nodiscard]] virtual bool canAttack(const object::Object& unit, const object::Object& other) const = 0;
    /// A creature's cache record (orig: CGUnit_C+0x964; its rank at +0x18, its type flags at +0xC): null for
    /// a player, or while the server has not answered the query yet.
    [[nodiscard]] virtual const net::CreatureName* creature(const object::Object& unit) const = 0;

    // --- loot (T-0331): the server's window, the item cache, and what LootSlot/CloseLoot send ---------------
    /// The open loot window by the server's table slot (client::Session::lootWindow); nullopt for none.
    struct Loot {
        std::uint64_t guid = 0;
        std::uint8_t type = 0;
        std::uint32_t money = 0; ///< copper; 0 once taken or cleared
        std::array<std::optional<net::LootItem>, net::kMaxLootSlots> slots{};
    };
    [[nodiscard]] virtual std::optional<Loot> loot() const { return std::nullopt; }
    /// The auto-loot flag the right-click set (player +0x18E8: autoLootDefault XOR AUTOLOOTTOGGLE, 0x00513700).
    [[nodiscard]] virtual bool autoLoot() const { return false; }
    /// An item's cache record; the first call asks the server. Null until it answered.
    [[nodiscard]] virtual const net::ItemStats* item(std::uint32_t /*entry*/) const { return nullptr; }
    /// ItemDisplayInfo's inventory icon for `displayId` ("INV_Misc_Pelt_Wolf_01"); empty for none.
    [[nodiscard]] virtual std::string itemIcon(std::uint32_t /*displayId*/) const { return {}; }
    /// CMSG_LOOT_MONEY / CMSG_AUTOSTORE_LOOT_ITEM (the server's table slot) / CMSG_LOOT_RELEASE.
    virtual bool lootMoney() { return false; }
    virtual bool lootItem(std::uint8_t /*slot*/) { return false; }
    virtual void closeLoot() {}

    // --- items (T-0332): what PickupContainerItem and friends send (Session::swapInvItem, swapItem, autoEquipItem)
    virtual void swapInvItem(std::uint8_t /*dstSlot*/, std::uint8_t /*srcSlot*/) {}
    virtual void swapItem(std::uint8_t /*dstBag*/, std::uint8_t /*dstSlot*/, std::uint8_t /*srcBag*/,
                          std::uint8_t /*srcSlot*/) {}
    virtual void autoEquipItem(std::uint8_t /*bag*/, std::uint8_t /*slot*/) {}
    virtual void autoStoreBagItem(std::uint8_t /*srcBag*/, std::uint8_t /*srcSlot*/, std::uint8_t /*dstBag*/) {}
};

/// What a unit token resolves to (orig: 0x0060ABF0). `valid` is false for text that is no token (nor a
/// name); a valid token naming no unit has guid kNoUnit ("none", or "target" without one), as the
/// client's 0xFFFFFFFFFFFFFFFE that no object has.
struct UnitToken {
    bool valid = false;
    std::uint64_t guid = 0;
};
inline constexpr std::uint64_t kNoUnit = 0xFFFFFFFFFFFFFFFEull;

/// Resolves `token` the client's way: a base ("player", "pet", "vehicle", "target", "mouseover", "focus",
/// "npc", "questnpc", "none", "partyN", "partypetN", "raidN", "raidpetN", "bossN", "arenaN", "arenapetN",
/// "commentatorN"), any number of "target"/"pet" suffixes (an optional '-' before each), else the name of
/// the player or its pet (0x0060A630; the group's names once there is a group). There is no group, vehicle,
/// boss frame or arena yet, so their tokens name no unit. Case-insensitive, as 0x0076E780 compares.
[[nodiscard]] UnitToken resolveUnit(const GameWorld& world, std::string_view token);

/// The tokens the client fires a unit event with for `guid`, in its order (orig: 0x0060BB70): "player",
/// "pet", "target", "focus" (and the group's, once there is one). Mouseover is not one of them.
[[nodiscard]] std::vector<std::string> unitTokens(const GameWorld& world, std::uint64_t guid);

/// The unit-field events (orig: the name table 0x00C24EB0, filled by 0x00608880): an id below 0x8E is the
/// field's index counted from the unit fields (UNIT_FIELD_HEALTH 0x18 - 6 = 18 = UNIT_HEALTH). Null for a
/// field the client fires nothing for.
[[nodiscard]] const char* unitFieldEvent(std::size_t unitField);

/// The field watchers the client keeps on the units it shows (orig: 0x00614190, CMirrorHandler): every
/// unit field with an event, compared with its last value; a change fires the event once for each of the
/// unit's tokens. The client watches a unit while it has a role (CGUnit_C+0xA90, orig 0x00720960): the
/// player, its pet, the target, the focus (and the group). It compares each SMSG_UPDATE_OBJECT values block
/// (0x004D5150); we compare once a frame, so two changes in one frame fire one event - the handlers read
/// the values then, which are the same.
class UnitEventWatch {
public:
    struct Event {
        std::string name; ///< UNIT_HEALTH, ...
        std::string unit; ///< the token, arg1
    };
    /// The events since the last call, in field order per unit, the player first. A unit that just got a
    /// role (or came into range) starts from its values now and fires nothing for them. UNIT_NAME_UPDATE
    /// comes when a watched unit's name turns up in the caches.
    std::vector<Event> poll(const GameWorld& world);

private:
    struct Watched {
        std::uint64_t guid = 0;
        std::uint32_t version = 0;               ///< Object::valuesVersion when last compared
        bool named = false;                      ///< its name was known (UNIT_NAME_UPDATE when it becomes so)
        std::vector<std::uint32_t> old;          ///< the unit fields as last seen
        std::array<std::uint32_t, 38> visible{}; ///< a player's PLAYER_VISIBLE_ITEM fields as last seen
    };
    /// One watched unit against its last values: UNIT_NAME_UPDATE, then a field event per changed range.
    static void compare(const GameWorld& world, const object::Object& unit, Watched& was,
                        std::span<const std::uint32_t> watched, std::vector<Event>& events);
    std::vector<Watched> m_units;
};

} // namespace ow::ui
