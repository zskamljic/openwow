#pragma once
// Group loot rolls as the client keeps them (LootRoll.cpp; docs/protocol/loot.md "Group loot"): a PendingLootRoll
// per item the server starts a roll for, at most four of them shown as roll windows at once (the rest wait in
// arrival order), the answers RollOnLoot sends, and the results that end them. The session feeds it the packets and
// the item cache's answers; the UI reads the records (GetLootRollItemInfo, GetLootRollTimeLeft) and fires the events.

#include "ow/net/loot.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace ow::client {

// orig: PendingLootRoll (0x58 bytes, the list at 0x00ADA7B8).
struct PendingLootRoll {
    std::int32_t id = 0;           // +0x08, from a counter (0x00CA0690) that starts at 0; the Lua functions' rollID
    net::RollItem item;            // guid +0x10, slot +0x18, itemId +0x1C, randomPropertyId +0x20, randomSuffix +0x24
    std::uint32_t count = 0;       // +0x28
    std::uint32_t expiresAt = 0;   // +0x2C: arrival time + the countdown (session ms)
    std::uint32_t countdownMs = 0; // +0x44
    std::uint8_t voteMask = 0;     // +0x48: bit 1 << roll type (1 need, 2 greed, 3 disenchant) may be sent
    bool rolled = false;           // +0x30: an answer went out
    bool queued = false;           // +0x41: waiting for one of the four windows
    bool done = false;             // +0x42: no window any more (answered); a result then cancels nothing
    bool cached = false;           // the item cache answered; START_LOOT_ROLL waits for it (0x006FB1F0)
};

// What the roll windows hear: START_LOOT_ROLL (rollID, rollTime), CANCEL_LOOT_ROLL (rollID).
struct LootRollEvent {
    enum class Kind : std::uint8_t { Start, Cancel };
    Kind kind = Kind::Start;
    std::int32_t id = 0;
    std::uint32_t countdownMs = 0; // Start only
};

// A roll's chat line once the item (and the player's name) are cached: SMSG_LOOT_ROLL (0x006FA840), SMSG_LOOT_ROLL_WON
// (0x006FB700) or SMSG_LOOT_ALL_PASSED (0x006FB470). Which LOOT_ROLL_* text it becomes is the UI's (showLootSpam).
struct LootRollNotice {
    enum class Kind : std::uint8_t { Roll, Won, AllPassed };
    Kind kind = Kind::Roll;
    net::RollItem item;
    std::uint64_t player = 0; // the roller or the winner; 0 for AllPassed
    std::int8_t number = 0;   // the roll; negative (128 on AzerothCore) for a choice without a roll yet
    std::uint8_t type = 0;    // 0 pass (or need chosen when number >= 0), 1 need, 2 greed, 3 disenchant
    bool autoPass = false;
};

class LootRolls {
public:
    static constexpr int kMaxShown = 4; // 0x00CA0694's limit

    // SMSG_LOOT_START_ROLL for our map (0x006FB2C0): the record goes at the end of the list at once; its window
    // waits for the item cache (itemCached). Returns the new record's id.
    std::int32_t start(const net::LootStartRoll& roll, std::uint32_t now);
    // The item cache answered for record `id` (0x006FB1F0): found -> START_LOOT_ROLL while fewer than four are
    // shown, else queued; not found -> the record is deleted.
    void itemCached(std::int32_t id, bool found);

    // What RollOnLoot / ConfirmLootRoll (0x006FBC70) decided for a record.
    enum class Answer : std::uint8_t {
        None,              // no such record, already answered, or the vote mask refuses the type
        Sent,              // CMSG_LOOT_ROLL goes out (the caller sends it): CANCEL_LOOT_ROLL, the next queued shown
        ConfirmBind,       // CONFIRM_LOOT_ROLL(id, type): a bind-on-pickup item, not confirmed yet
        ConfirmDisenchant, // CONFIRM_DISENCHANT_ROLL(id, 3): disenchanting an item above uncommon
    };
    // `bonding` and `quality` are the item cache's (+0x178, +0x14); nullopt while it lacks the item (no
    // confirmation is asked then).
    struct ItemFacts {
        std::uint32_t bonding = 0;
        std::uint32_t quality = 0;
    };
    // The type is Lua's number as an int: one the vote mask has no bit for (8 and up too) sends nothing.
    Answer roll(std::int32_t id, std::int32_t type, bool confirmed, std::optional<ItemFacts> item);

    // SMSG_LOOT_ROLL_WON / SMSG_LOOT_ALL_PASSED: the record for (guid, slot) (0x006FB100), whose id the result
    // carries; nullopt when there is none (the client makes a stand-in that is done and in no list).
    [[nodiscard]] std::optional<std::int32_t> find(std::uint64_t lootGuid, std::uint32_t slot) const;
    // The result's line went out (0x006FB700 / 0x006FB470): a record not done gets CANCEL_LOOT_ROLL and gives
    // back a window (even one that was still queued, as the client's count does); the record goes; queued ones
    // are shown. nullopt: the stand-in, only the queued ones.
    void finish(std::optional<std::int32_t> id);

    // A new world loads (World_LoadPending -> 0x006FAFD0): every record not done is passed on (returned, for the
    // caller to send CMSG_LOOT_ROLL 0 each), the shown ones cancelled; all go.
    std::vector<net::RollItem> passAll();
    // Leaving the world (0x006FAFB0): all go, nothing sent or fired.
    void clear();

    [[nodiscard]] const std::vector<PendingLootRoll>& rolls() const { return m_rolls; }
    // 0x006FB150: the record by id, nullptr for none.
    [[nodiscard]] const PendingLootRoll* byId(std::int32_t id) const;
    [[nodiscard]] int shown() const { return m_shown; }
    std::vector<LootRollEvent> takeEvents();

private:
    PendingLootRoll* find(std::int32_t id);
    void showQueued(); // 0x006FB180
    void announce(PendingLootRoll& roll);

    std::vector<PendingLootRoll> m_rolls; // in arrival order, as the client's list
    std::vector<LootRollEvent> m_events;
    std::int32_t m_nextId = 0;
    int m_shown = 0;
};

} // namespace ow::client
