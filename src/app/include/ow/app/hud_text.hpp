#pragma once

// What the HUD says, apart from how it draws it: the combat text's words and colours, the chat box's
// prefixes and colours, the unit frame's numbers. Pure functions over packets and update fields, so
// they are tested (tests/hud_test.cpp) while the drawing stays in src/app/hud.cpp.

#include "ow/client/session.hpp"
#include "ow/core/format.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/combat.hpp"
#include "ow/object/object_manager.hpp"

#include <glm/vec4.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ow::app {

// The word for a swing that dealt nothing, from the victim state SMSG_ATTACKERSTATEUPDATE carries;
// empty for a hit. The client builds the same list from its own table (FUN_0074D4C0 / FUN_0074D4F0).
[[nodiscard]] std::string_view missWord(std::uint32_t victimState);

// A number or a word that floats up over a unit (the client's CombatText).
struct CombatText {
    std::uint64_t guid = 0; // over whom; 0: over our own character
    std::string text;
    glm::vec4 color{1.0f};
};
// One swing or spell: the miss word, "+N" for a heal or a power gain, else the number - a crit
// yellow, damage we took red, a spell's damage yellow and a swing's white, as CombatText.lua
// colours them.
[[nodiscard]] CombatText combatText(const client::CombatEvent& event, std::uint64_t self);
// What a refused swing says over us (FUN_006CEE70 puts it in the chat frame).
[[nodiscard]] CombatText swingErrorText(net::SwingError error);

// One line of the interim chat box. `line` and `color` are what the box draws; they are built when
// the line arrives and again when its sender's name does (setName), never per frame.
struct ChatEntry {
    std::uint64_t sender = 0;
    net::ChatType type = net::ChatType::Say;
    std::string name;
    std::string text; // without the client's colour codes (net::stripChatCodes)
    bool ours = false, notification = false;
    std::string line;
    glm::vec4 color{1.0f};

    // A line from the session; `self` is our guid. The server's lines are "[server] ...", whispers
    // "X whispers: ..." / "to X: ...", channel lines "[Channel] ..." and the rest "X: ...".
    [[nodiscard]] static ChatEntry from(const client::Session::ChatLine& line, std::uint64_t self);
    // The sender's name, once the session's name cache has it.
    void setName(std::string_view senderName);
    // Wants a name from the cache: one the packet did not carry.
    [[nodiscard]] bool needsName() const { return name.empty() && !notification && sender != 0; }

private:
    void style();
};

// UNIT_FIELD_POWER1.. by type: mana, rage, focus, energy, happiness, runes, runic power.
inline constexpr std::uint8_t kPowerTypes = 7;
// Rage and runic power are kept in tenths (UNIT_FIELD_BYTES_0 byte 3 = 1 or 6).
[[nodiscard]] constexpr bool powerInTenths(std::uint8_t type) { return type == 1 || type == 6; }
// A unit's power as the frame shows it: its type and the values in the units the player knows.
struct PowerShown {
    std::uint8_t type = 0;
    std::uint32_t current = 0, max = 0;
};
// Nothing for a unit without power of a known type (max 0, or a type past runic power).
[[nodiscard]] std::optional<PowerShown> powerShown(const object::Object& o);

using UnitTextBuffer = core::FormatBuffer<32>;
// "12", "12+" for an elite or rare elite (rank 1, 2), "??" for a boss (rank 3).
[[nodiscard]] std::string_view levelText(std::uint32_t level, std::uint32_t rank, UnitTextBuffer& buf);
// "Dead", or "current / max".
[[nodiscard]] std::string_view healthText(const object::Object& o, UnitTextBuffer& buf);

// The mirror timer bars (breath, fatigue, feign death; MirrorTimer.lua). The name the UI gets for a
// net::MirrorTimerType ("BREATH", ...; "UNKNOWN" past feign death, as 0x00519A50 says).
[[nodiscard]] std::string_view mirrorTimerName(std::uint32_t type);
// The GlobalStrings key of the bar's label when the timer names no spell (0x005199A0: "%s_LABEL").
[[nodiscard]] std::string_view mirrorTimerLabelKey(std::uint32_t type);
// MirrorTimerColors: fatigue yellow, breath blue, feign death orange.
[[nodiscard]] glm::vec4 mirrorTimerColor(std::uint32_t type);
// How full the bar is, 0..1: the value now over the maximum, clamped as the status bar does.
[[nodiscard]] float mirrorTimerFill(const client::MirrorTimer& timer, std::uint32_t now);

} // namespace ow::app
