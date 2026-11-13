#include "ow/app/hud_text.hpp"

#include "ow/app/palette.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>

namespace ow::app {
namespace {

namespace uf = net::uf;
using glm::vec4;

// Combat text: what we dealt, what we took, a crit, and the words for a miss or a refused swing.
// The client's own colours (CombatText.lua) are yellow crits, white damage and grey/white miss words.
constexpr vec4 kDamage{1.0f, 1.0f, 1.0f, 1.0f};
constexpr vec4 kDamageTaken{1.0f, 0.35f, 0.3f, 1.0f};
constexpr vec4 kCrit{1.0f, 0.82f, 0.0f, 1.0f};
constexpr vec4 kSpellDamage{1.0f, 1.0f, 0.3f, 1.0f};
constexpr vec4 kHeal{0.2f, 1.0f, 0.2f, 1.0f};
constexpr vec4 kMissWord{0.85f, 0.85f, 0.85f, 1.0f};
constexpr vec4 kErrorWord{1.0f, 0.4f, 0.4f, 1.0f};
// Chat: our own lines, whispers and channel lines; the server's are gold.
constexpr vec4 kOurs{1.0f, 1.0f, 1.0f, 1.0f};
constexpr vec4 kWhisper{0.75f, 0.6f, 1.0f, 1.0f};
constexpr vec4 kChannel{0.65f, 0.9f, 0.65f, 1.0f};
// MirrorTimer.lua's MirrorTimerColors, by type.
constexpr std::array kMirrorTimerColors{
    vec4{1.0f, 0.9f, 0.0f, 1.0f},
    vec4{0.0f, 0.5f, 1.0f, 1.0f},
    vec4{1.0f, 0.7f, 0.0f, 1.0f},
};
static_assert(std::size(kMirrorTimerColors) == net::kMirrorTimerTypes);

} // namespace

std::string_view missWord(std::uint32_t victimState) {
    switch (victimState) {
    case 2: return "Dodge";
    case 3: return "Parry";
    case 4:
    case 5: return "Block";
    case 6: return "Miss";
    default: return {};
    }
}

CombatText combatText(const client::CombatEvent& event, std::uint64_t self) {
    if (const auto word = missWord(event.victimState); !word.empty() && event.damage == 0) {
        return {.guid = event.target, .text = std::string(word), .color = kMissWord};
    }
    if (event.kind == client::CombatEvent::Kind::Heal || event.kind == client::CombatEvent::Kind::PeriodicHeal ||
        event.kind == client::CombatEvent::Kind::Energize) {
        return {.guid = event.target, .text = std::format("+{}", event.damage), .color = kHeal};
    }
    const bool taken = event.target == self;
    vec4 color = kDamage;
    if (event.crit) {
        color = kCrit;
    } else if (taken) {
        color = kDamageTaken;
    } else if (event.spellId != 0) {
        color = kSpellDamage;
    }
    return {.guid = event.target, .text = std::format("{}", event.damage), .color = color};
}

CombatText swingErrorText(net::SwingError error) {
    std::string_view text;
    switch (error) {
    case net::SwingError::NotInRange: text = "Out of range"; break;
    case net::SwingError::BadFacing: text = "Wrong facing"; break;
    case net::SwingError::DeadTarget: text = "Target is dead"; break;
    case net::SwingError::CantAttack: text = "Unable to attack"; break;
    }
    return {.guid = 0, .text = std::string(text), .color = kErrorWord};
}

ChatEntry ChatEntry::from(const client::Session::ChatLine& line, std::uint64_t self) {
    ChatEntry entry;
    entry.sender = line.sender;
    entry.type = line.type;
    entry.notification = line.notification;
    entry.ours = line.sender == self;
    entry.name = line.senderName; // only what the packet carried; setName fills in the rest
    entry.text = net::stripChatCodes(line.text);
    entry.style();
    return entry;
}

void ChatEntry::setName(std::string_view senderName) {
    name = senderName;
    style();
}

void ChatEntry::style() {
    color = palette::kText;
    line.clear();
    // The server's own lines: a notification, or the type-0 system messages (module announcements,
    // zone names, most of what a fresh server says on login).
    if (notification || type == net::ChatType::System) {
        line = "[server] ";
        color = palette::kGold;
    } else if (type == net::ChatType::Whisper || type == net::ChatType::WhisperInform) {
        line = ours ? "to " + name + ": " : name + " whispers: ";
        color = kWhisper;
    } else if (type == net::ChatType::Channel) {
        line = "[" + (name.empty() ? text : name) + "] ";
        color = kChannel;
    } else if (!name.empty()) {
        line = name + ": ";
        color = ours ? kOurs : palette::kText;
    }
    line += text;
}

std::optional<PowerShown> powerShown(const object::Object& o) {
    PowerShown shown;
    shown.type = o.byte(uf::UNIT_FIELD_BYTES_0, 3);
    if (shown.type >= kPowerTypes) {
        return std::nullopt;
    }
    shown.current = o.u32(static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER1 + shown.type));
    shown.max = o.u32(static_cast<std::uint16_t>(uf::UNIT_FIELD_MAXPOWER1 + shown.type));
    if (powerInTenths(shown.type)) {
        shown.current /= 10;
        shown.max /= 10;
    }
    if (shown.max == 0) {
        return std::nullopt;
    }
    return shown;
}

std::string_view levelText(std::uint32_t level, std::uint32_t rank, UnitTextBuffer& buf) {
    if (rank == 3) {
        return "??";
    }
    if (rank == 1 || rank == 2) {
        return core::formatTo(buf, "{}+", level);
    }
    return core::formatTo(buf, "{}", level);
}

std::string_view healthText(const object::Object& o, UnitTextBuffer& buf) {
    if (object::isDead(o)) {
        return "Dead";
    }
    return core::formatTo(buf, "{} / {}", o.u32(uf::UNIT_FIELD_HEALTH), o.u32(uf::UNIT_FIELD_MAXHEALTH));
}

// orig: the type switch in NetClient_HandleMirrorTimer @ 0x00519A50 (and 0x005199A0, 0x00513EA0)
std::string_view mirrorTimerName(std::uint32_t type) {
    switch (static_cast<net::MirrorTimerType>(type)) {
    case net::MirrorTimerType::Exhaustion: return "EXHAUSTION";
    case net::MirrorTimerType::Breath: return "BREATH";
    case net::MirrorTimerType::FeignDeath: return "FEIGNDEATH";
    }
    return "UNKNOWN";
}

std::string_view mirrorTimerLabelKey(std::uint32_t type) {
    switch (static_cast<net::MirrorTimerType>(type)) {
    case net::MirrorTimerType::Exhaustion: return "EXHAUSTION_LABEL";
    case net::MirrorTimerType::Breath: return "BREATH_LABEL";
    case net::MirrorTimerType::FeignDeath: return "FEIGNDEATH_LABEL";
    }
    return "UNKNOWN_LABEL";
}

vec4 mirrorTimerColor(std::uint32_t type) {
    return type < std::size(kMirrorTimerColors) ? kMirrorTimerColors[type] : kMirrorTimerColors[2];
}

float mirrorTimerFill(const client::MirrorTimer& timer, std::uint32_t now) {
    if (timer.max == 0) {
        return 0.0f;
    }
    const auto value = std::clamp<std::int64_t>(timer.progressAt(now), 0, timer.max);
    return static_cast<float>(value) / static_cast<float>(timer.max);
}

} // namespace ow::app
