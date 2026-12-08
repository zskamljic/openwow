#pragma once

// What the session knows about spells (T-0126): the spells we know and our action bar (sent at
// login), every unit's cast in progress, our cooldowns, the auras on every unit we have heard about,
// and the events the app draws (cast bars, visuals, error text). Fed by Session's packet handlers;
// a plain class so it can be tested without a connection. Spell.dbc is not consulted here (ow::client
// does not load data): a cooldown of 0 is "the spell's own", which the app resolves.
// Packets: docs/protocol/spell.md.

#include "ow/client/runes.hpp"
#include "ow/net/pet.hpp"
#include "ow/net/spell.hpp"

#include <array>
#include <cstdint>
#include <flat_map>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace ow::client {

// A unit's cast in progress: from its SMSG_SPELL_START (with a cast time) to its GO or failure.
struct UnitCast {
    std::uint32_t spellId = 0;
    std::uint64_t target = 0;   // the unit it is cast at; 0 for none (itself, the ground)
    std::uint32_t start = 0;    // client clock
    std::uint32_t duration = 0; // ms, as the server sent it
    std::uint8_t castCount = 0;

    [[nodiscard]] float progress(std::uint32_t now) const {
        if (duration == 0) {
            return 1.0f;
        }
        const auto done = static_cast<float>(now - start) / static_cast<float>(duration);
        if (done < 0.0f) {
            return 0.0f;
        }
        if (done > 1.0f) {
            return 1.0f;
        }
        return done;
    }
};

// A unit's channel (orig: CGUnit_C+0xA80 the spell, +0xA84 the start, +0xA88 the end): from its MSG_CHANNEL_START
// until a MSG_CHANNEL_UPDATE of 0. The client keeps it past its end until then, and UnitChannelInfo (0x00612090)
// answers only before the end: `running`.
struct UnitChannel {
    std::uint32_t spellId = 0;
    std::uint32_t start = 0, end = 0; // client clock

    [[nodiscard]] bool running(std::uint32_t now) const { return static_cast<std::int32_t>(now - end) < 0; }
};

// A unit's trajectory window (orig: CGUnit_C+0xF68..+0xF70, docs/re/spell-rules.md "The 0x69 window"): from the send
// of one of its trajectory casts until that cast ends. A second trajectory cast is refused 0x69 while it is open.
struct TrajectoryWindow {
    std::uint32_t spellId = 0;   // +0xF68: the spell the send was for
    std::uint32_t sentAt = 0;    // +0xF6C: when the packet went out (0: nothing sent)
    std::uint32_t startedAt = 0; // +0xF70: when the server's SPELL_START for it arrived (0: not yet)

    [[nodiscard]] bool open() const { return sentAt != 0 && startedAt != 0; }
};

// The Spell.dbc words the channel and delay handlers decide by whether a unit's cast is shown at all (castShown).
struct SpellShowFlags {
    std::uint32_t attributes = 0, attributesEx3 = 0, attributesEx4 = 0;
};
// Who knows Spell.dbc (the app) answers for a spell id; nullopt for a spell that is not in it.
using SpellShowLookup = std::function<std::optional<SpellShowFlags>(std::uint32_t)>;

// Something that happened to a cast, for the app (visuals, the cast bar, error text).
struct SpellEvent {
    enum class Kind : std::uint8_t {
        Start,         // a cast began (castTime 0: an instant, the GO follows at once)
        Go,            // the spell went off: `hits` were hit
        Failed,        // the server refused our cast (SMSG_CAST_FAILED; `result` is a SpellCastResult)
        Interrupted,   // a cast in progress was stopped (SMSG_SPELL_FAILURE / _FAILED_OTHER; `result` too)
        ChannelStart,  // the unit began to channel (MSG_CHANNEL_START; `castTime` is the channel's length)
        ChannelUpdate, // its channel's end moved (MSG_CHANNEL_UPDATE; `castTime` is the time left)
        ChannelStop,   // its channel is over (MSG_CHANNEL_UPDATE with 0)
        Delayed,       // its cast was pushed back (SMSG_SPELL_DELAYED; `castTime` is the delay)
    };
    Kind kind = Kind::Start;
    std::uint64_t caster = 0, target = 0;
    std::uint32_t spellId = 0;
    std::uint64_t casterItem = 0; // Go: the item it was cast from, or the caster again (net::SpellCast)
    std::uint32_t castTime = 0;
    std::vector<std::uint64_t> hits;
    std::uint8_t result = 0;
    bool ours = false; // cast by us
    // Go: the caster is our charm or summon (0x0080FC4C); its cooldown goes on the pet list, not ours.
    bool pet = false;
    std::uint32_t at = 0;
    std::uint8_t castCount = 0; // the cast's counter (the client's castID, CGUnit_C+0xA5C)
    // Go, Failed, Interrupted: it ended the unit's cast in progress (the client then fires UNIT_SPELLCAST_STOP;
    // orig 0x007FECC0 compares the castID and spell with CGUnit_C+0xA5C/+0xA6C).
    bool endedCast = false;
    std::uint32_t castFlags = 0; // Start, Go: the packet's cast flags (cast_flag::Pending 0x1 keeps it out of the log)
    // Go: the target position (target_flag::DestLocation; a missile then flies to the point, orig: 0x008022D0), and
    // the trajectory missile's pitch and delay (cast_flag::AdjustMissile).
    std::optional<std::array<float, 3>> destination;
    float missileElevation = 0.0f;
    std::uint32_t missileDelay = 0;
};

// A cooldown on one of our spells. `duration` 0 means the spell's own (Spell.dbc's recovery time).
struct Cooldown {
    std::uint32_t start = 0, duration = 0; // client clock, ms
};

// A cooldown our client started itself when our own cast went off: the server sends none for an ordinary cast. One
// entry of the client's cooldown list (0x00D3F5B0, 0x30 bytes: +8 spell, +0xC item entry, +0x10 start, +0x14
// recovery, +0x18 category, +0x1C category start, +0x20 category recovery, +0x24 on event; docs/re/spell-rules.md
// "Cooldowns"). orig: Spell_C_HandleSpellGo @ 0x0080E1B0 (0x0080F86D..0x0080FC2F).
struct StartedCooldown {
    std::uint32_t item = 0;  // the entry of the item it was cast from, or 0
    std::uint32_t start = 0; // client clock, ms
    std::uint32_t recovery = 0, category = 0, categoryRecovery = 0;
    // It starts at SMSG_COOLDOWN_EVENT (Attributes 0x02000000, or an item's SpellCategory flag 4): until then the
    // spell is not ready, however long that takes.
    bool onEvent = false;
};

// An aura slot on a unit, with the client clock it was received at so the time left can be counted.
struct Aura {
    net::AuraSlot slot;
    std::uint32_t at = 0;

    [[nodiscard]] bool timed() const { return (slot.flags & net::aura_flag::Duration) != 0 && slot.duration != 0; }
    // ms left at `now`; 0 for an aura without a duration.
    [[nodiscard]] std::uint32_t left(std::uint32_t now) const {
        if (!timed()) {
            return 0;
        }
        const auto gone = now - at;
        return gone >= slot.remaining ? 0 : slot.remaining - gone;
    }
};

// A unit's shown auras in the order UnitAura counts them (orig: the two (slot, spell) arrays CGUnit_C+0xDD4 and
// +0xE58, the second for the "RAID" filter). The client sorts them when asked, if an aura update came since
// (flag 0x40000 of CGUnit_C+0xA30, cleared by 0x0072F5D0), and the order depends on what was listed before, so the
// lists live with the unit's auras. Who sorts them needs Spell.dbc and the player's spells: app::sortAuras.
struct AuraOrder {
    struct Entry {
        std::uint8_t slot = 0;
        std::uint32_t spellId = 0;
        bool operator==(const Entry&) const = default;
    };
    std::vector<Entry> all, raid;
    bool sorted = false; // no aura update since the lists were sorted
};

// What our talents and auras add to our class's spells, per SpellFamilyFlags bit and modifier op: the client's two
// tables at 0x00D3C658 (flat) and 0x00D397D8 (percent), set by SMSG_SET_FLAT/PCT_SPELL_MODIFIER.
struct SpellModifiers {
    std::array<std::int32_t, net::kSpellModifierBits * net::kSpellModifierOps> flat{}, pct{};
};

class SpellState {
public:
    void setSelf(std::uint64_t self) { m_self = self; }

    // Packets, in the session's words. `now` is the client clock.
    void initialSpells(const net::InitialSpells& spells, std::uint32_t now);
    // SMSG_LEARNED_SPELL (0x006E7D60 -> 0x006E7B00), SMSG_SUPERCEDED_SPELL (0x006E7E00: the old rank goes, the new
    // comes) and SMSG_REMOVED_SPELL (0x006E7840 -> 0x006E71D0): the known spells, which the spellbook is built from.
    // The companion lists follow known() in app::Companions; the rest of those functions (the announcement, the
    // talent and glyph lists) is not done yet.
    void learnSpell(const net::SpellChange& change);
    void supersedeSpell(const net::SpellChange& change);
    void removeSpell(const net::SpellChange& change);
    void actionButtons(const net::ActionButtons& buttons);
    // One slot changed by us (CMSG_SET_ACTION_BUTTON); out-of-range slots are ignored.
    void setAction(std::size_t slot, std::uint32_t action);
    void spellStart(const net::SpellCast& cast, std::uint32_t now);
    // `pet`: the caster's CHARMEDBY or SUMMONEDBY is us (orig: 0x0080FC4C), so the GO starts a pet cooldown.
    void spellGo(const net::SpellCast& cast, std::uint32_t now, bool pet = false);
    void castFailed(const net::CastFailed& failed, std::uint32_t now);
    void spellFailure(const net::SpellFailure& failure, std::uint32_t now);
    // MSG_CHANNEL_START (0x00801C90), MSG_CHANNEL_UPDATE (0x00801DB0) and SMSG_SPELL_DELAYED (0x00801B80), for a
    // unit that is in the world (the session checks, as the handlers look the unit up).
    void channelStart(const net::ChannelStart& start, std::uint32_t now);
    void channelUpdate(const net::CastTimeChange& update, std::uint32_t now);
    void spellDelayed(const net::CastTimeChange& delay, std::uint32_t now);
    // Spell.dbc for those three (castShown). Without it (tests, a headless client) every spell is shown.
    void setSpellShowLookup(SpellShowLookup lookup) { m_showLookup = std::move(lookup); }
    void spellCooldown(const net::SpellCooldown& cooldown, std::uint32_t now);
    void cooldownEvent(const net::CooldownEvent& event, std::uint32_t now);
    void clearCooldown(const net::CooldownEvent& event);
    // SMSG_PET_SPELLS (0x005D6B90): our pet's guid, and the cooldowns the server sends with its bar. A zero guid
    // dismisses the bar and its cooldowns. The server's later spell/cooldown packets for this guid use the pet list.
    void petSpells(std::uint64_t pet, const std::vector<net::PetSpellCooldown>& cooldowns, std::uint32_t now);
    // Our own cast went off (SpellBar works the values out from Spell.dbc and the item; one entry per spell).
    void startCooldown(std::uint32_t spellId, const StartedCooldown& cooldown);
    // The same for a cast by our pet; SpellBar uses the pet's haste and our spell-modifier tables.
    void startPetCooldown(std::uint32_t spellId, const StartedCooldown& cooldown);
    // A server NOT_READY for a spell the client thinks is waiting on its event: drop those entries (0x00807DA0).
    // `item` and `category` are the cast's item entry (0 for none) and the spell's category.
    bool clearEventCooldown(std::uint32_t spellId, std::uint32_t item, std::uint32_t category);
    // Counts the changes to our cooldowns (the server's, the events, the clears and the ones we start): the UI
    // fires its cooldown events when it moves (orig: the calls of 0x0053BAC0 and 0x005D6F10 in those handlers).
    [[nodiscard]] std::uint32_t cooldownChanges() const { return m_cooldownChanges; }
    void auraUpdate(const net::AuraUpdate& update, std::uint32_t now);
    // A death knight's runes (runes.hpp): the rune packets, and our casts' rune lists in spellStart/spellGo. The
    // regeneration rates are PLAYER_RUNE_REGEN_1..4, which the session hands over before the packets.
    void setRuneRegen(const RuneState::Regen& regen) { m_runeRegen = regen; }
    void resyncRunes(const net::RuneResync& resync, std::uint32_t now) { m_runes.resync(resync, now, m_runeRegen); }
    void convertRune(const net::RuneConversion& conversion) { m_runes.convert(conversion); }
    void addRunePower(const net::RunePower& power, std::uint32_t now) { m_runes.addPower(power, now, m_runeRegen); }
    void updateRunes(std::uint32_t now) { m_runes.update(now); }
    [[nodiscard]] const RuneState& runes() const { return m_runes; }
    void spellModifier(const net::SpellModifierUpdate& update, bool pct) {
        (pct ? m_modifiers.pct : m_modifiers.flat)[std::size_t{update.bit} * net::kSpellModifierOps + update.op] =
            update.value;
    }
    [[nodiscard]] const SpellModifiers& modifiers() const { return m_modifiers; }
    // The unit is gone (SMSG_DESTROY_OBJECT or an out-of-range block): its cast, auras and queued aura updates
    // go with it.
    void forget(std::uint64_t guid);

    // Our own cast request: the counter the server's answers will echo (1..255, as the client wraps it).
    std::uint8_t nextCastCount();

    [[nodiscard]] const std::vector<std::uint32_t>& known() const { return m_known; }
    // Changes only when the sorted known-spell list changes; consumers can invalidate derived lists in O(1).
    [[nodiscard]] std::uint64_t knownGeneration() const { return m_knownGeneration; }
    // How many SMSG_INITIAL_SPELLS came: the client builds its lists anew on each (entering the world, 0x006E7F50,
    // adds the spells without announcing them), and announces the spells learned after.
    [[nodiscard]] std::uint32_t initialSpellsCount() const { return m_initialSpellsCount; }
    [[nodiscard]] bool knows(std::uint32_t spellId) const;
    [[nodiscard]] const std::array<std::uint32_t, net::kActionButtons>& actionBar() const { return m_actions; }
    // A unit's cast in progress, or null.
    [[nodiscard]] const UnitCast* castOf(std::uint64_t caster) const;
    [[nodiscard]] const std::flat_map<std::uint64_t, UnitCast>& casts() const { return m_casts; }
    // A trajectory cast of `caster` went out (orig: FUN_006FBE30 0x006FBE30, called at 0x0080B479 once the packet is
    // written): remembers the spell and the send time, the start time waiting for the server's SPELL_START.
    void trajectorySent(std::uint64_t caster, std::uint32_t spellId, std::uint32_t now);
    // The caster's trajectory window, or null when it has none (orig: the unit's +0xF68.. fields; FUN_006FBEB0
    // 0x006FBEB0 answers TrajectoryWindow::open).
    [[nodiscard]] const TrajectoryWindow* trajectoryWindowOf(std::uint64_t caster) const;
    // A unit's channel, or null; it may be past its end (UnitChannel::running).
    [[nodiscard]] const UnitChannel* channelOf(std::uint64_t caster) const;
    // Our cooldown on `spellId` as the server set it, or null.
    [[nodiscard]] const Cooldown* cooldownOf(std::uint32_t spellId) const;
    // All of them, by spell id: a spell's category cooldown also holds the others of its category.
    [[nodiscard]] const std::unordered_map<std::uint32_t, Cooldown>& cooldowns() const { return m_cooldowns; }
    // The ones we started ourselves (startCooldown), by spell id.
    [[nodiscard]] const std::unordered_map<std::uint32_t, StartedCooldown>& startedCooldowns() const {
        return m_started;
    }
    // The pet's list (the original's list index 1), as GetPetActionCooldown reads it.
    [[nodiscard]] const Cooldown* petCooldownOf(std::uint32_t spellId) const;
    [[nodiscard]] const std::unordered_map<std::uint32_t, Cooldown>& petCooldowns() const { return m_petCooldowns; }
    [[nodiscard]] const std::unordered_map<std::uint32_t, StartedCooldown>& petStartedCooldowns() const {
        return m_petStarted;
    }
    [[nodiscard]] std::uint64_t petGuid() const { return m_pet; }
    // The auras on `unit` by slot (empty slots are left out).
    [[nodiscard]] const std::flat_map<std::uint8_t, Aura>* aurasOf(std::uint64_t unit) const;
    // The unit's aura lists, for the one who sorts them; null for a unit no aura update came for. They stay while
    // the unit does (forget), also once its last aura is gone, as the client's unit keeps its arrays.
    [[nodiscard]] AuraOrder* auraOrder(std::uint64_t unit) const;
    // The units the aura updates since the last call were for, one entry per packet (the client queues UNIT_AURA
    // at the end of each, 0x0072F5D0).
    std::vector<std::uint64_t> takeAuraUpdates() { return std::exchange(m_auraUpdates, {}); }
    // Changes whenever a unit's auras change (update or removal); consumers can skip derived aura work in O(1).
    [[nodiscard]] std::uint64_t auraGeneration() const { return m_auraGeneration; }

    std::vector<SpellEvent> takeEvents() { return std::exchange(m_events, {}); }

private:
    // Our own cast's rune list, if it has one: the runes it spent (the cast packets' cast_flag::RuneList).
    void spendRunes(const net::SpellCast& cast, std::uint32_t now);
    // The test the channel and delay handlers share: whether `caster`'s cast of the spell is tracked and shown.
    [[nodiscard]] bool castShown(std::uint32_t spellId, std::uint64_t caster, bool channel) const;
    void castChanged(SpellEvent::Kind kind, std::uint64_t caster, std::uint32_t spellId, std::uint32_t time,
                     std::uint8_t castCount, std::uint32_t now);
    // orig: FUN_006FBE80 0x006FBE80 (from Spell_C_SignalCastEnd 0x007FEC00): an ended cast clears the caster's
    // trajectory window when it is the spell that was sent.
    void trajectoryEnded(std::uint64_t caster, std::uint32_t spellId);
    std::uint64_t m_self = 0, m_pet = 0;
    SpellModifiers m_modifiers;
    RuneState m_runes;
    RuneState::Regen m_runeRegen{};
    std::vector<std::uint32_t> m_known;
    std::uint64_t m_knownGeneration = 0;
    std::uint32_t m_initialSpellsCount = 0;
    std::array<std::uint32_t, net::kActionButtons> m_actions{};
    std::flat_map<std::uint64_t, UnitCast> m_casts;
    std::flat_map<std::uint64_t, UnitChannel> m_channels;
    std::flat_map<std::uint64_t, TrajectoryWindow> m_trajectoryWindows;
    SpellShowLookup m_showLookup;
    std::unordered_map<std::uint32_t, Cooldown> m_cooldowns, m_petCooldowns;
    // SMSG_SPELL_COOLDOWN flag 1: the cooldown starts later, at its SMSG_COOLDOWN_EVENT.
    std::unordered_map<std::uint32_t, std::uint32_t> m_deferred, m_petDeferred;
    std::unordered_map<std::uint32_t, StartedCooldown> m_started, m_petStarted;
    // When SMSG_COOLDOWN_EVENT last came for a spell with no entry waiting for it (startCooldown).
    std::unordered_map<std::uint32_t, std::uint32_t> m_eventsSeen, m_petEventsSeen;
    std::uint32_t m_cooldownChanges = 0;
    struct UnitAuras {
        std::flat_map<std::uint8_t, Aura> slots;
        mutable AuraOrder order;
    };
    std::unordered_map<std::uint64_t, UnitAuras> m_auras;
    std::vector<std::uint64_t> m_auraUpdates;
    std::uint64_t m_auraGeneration = 0;
    std::vector<SpellEvent> m_events;
    std::uint8_t m_castCount = 0;
};

} // namespace ow::client
