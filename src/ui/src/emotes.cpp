/// @file emotes.cpp
/// Text emotes, read from the client's DoEmote (0x00500980), CMSG writer (0x006DD9E0) and SMSG line
/// builder (0x00503660). docs/re/chat-frame.md and docs/protocol/chat.md.

#include "ow/ui/emotes.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/ui/chat.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

// The client's fallback order at 0x00503830: gender-specific id, plain id, then a "no target" variant.
std::string_view textEmoteFormat(const db::Database& db, const db::RecordView& emote, std::uint32_t variant) {
    const auto texts = db.table<db::schema::EmotesTextData>();
    if (!texts) {
        return {};
    }
    const auto textFor = [&](std::uint32_t index) -> std::string_view {
        if (index >= db::schema::EmotesText::kTextDataCount) {
            return {};
        }
        const auto id = emote.getUInt32(db::schema::EmotesText::kTextData + index * 4);
        if (id == 0) {
            return {};
        }
        const auto text = texts->get().find(id);
        return text ? text->getString(db::schema::EmotesTextData::kText) : std::string_view{};
    };
    if (const auto format = textFor(variant | 8U); !format.empty()) {
        return format;
    }
    if (const auto format = textFor(variant); !format.empty()) {
        return format;
    }
    const std::uint32_t noTarget = (variant & ~1U) | 4U;
    if (const auto format = textFor(noTarget | 8U); !format.empty()) {
        return format;
    }
    return textFor(noTarget);
}

} // namespace

std::optional<std::uint32_t> textEmoteId(const db::Database& db, std::string_view name) {
    const auto table = db.table<db::schema::EmotesText>();
    if (!table || name.empty()) {
        return std::nullopt;
    }
    // 0x00500A30: __strnicmp(record + 4, name, INT_MAX) over all 252 records. The client returns
    // without a packet when nothing matches, rather than raising a Lua error.
    for (const auto& row : table->get()) {
        if (core::iequals(row.getString(db::schema::EmotesText::kName), name)) {
            return row.getUInt32(db::schema::EmotesText::kId);
        }
    }
    return std::nullopt;
}

std::optional<TextEmoteLine> textEmoteLine(const db::Database& db, const GameWorld& world, std::uint64_t sender,
                                           std::uint32_t emoteId, std::string_view targetName) {
    const auto emotes = db.table<db::schema::EmotesText>();
    if (!emotes) {
        return std::nullopt;
    }
    const auto emote = emotes->get().find(emoteId);
    if (!emote) {
        return std::nullopt;
    }

    const std::uint64_t player = world.player();
    const auto* unit = world.objects().find(sender);
    std::string senderName = unit != nullptr ? std::string(world.name(*unit)) : std::string{};
    if (senderName.empty() && sender == player) {
        senderName = std::string(world.playerName(player));
    }
    // 0x00503660: bit 0 when the target is the player, bit 1 when the sender is, bit 2 when there is
    // no target name. The gender bit 8 selects three more ids; no row in 3.3.5a's EmotesText.dbc has
    // those filled, so the client's lookup falls back to the same ids we use here.
    const bool self = sender != 0 && sender == player;
    const bool targetIsPlayer = !targetName.empty() && core::iequals(targetName, world.playerName(player));
    std::uint32_t variant = 0;
    if (self) {
        variant = 2;
    } else if (targetIsPlayer) {
        variant = 1;
    }
    if (targetName.empty()) {
        variant |= 4U;
    }
    const auto format = textEmoteFormat(db, *emote, variant);
    if (format.empty()) {
        return std::nullopt;
    }

    // 0x00503846: the sender fills the first "%s", the target the second; a target that is the player
    // yields a text with no second placeholder ("%s waves at you."), and a sender that is the player
    // one with no sender placeholder ("You wave at %s.").
    std::array<std::string, 2> args{};
    std::size_t count = 0;
    if (!self) {
        args[count++] = senderName;
    }
    if (!targetName.empty() && !targetIsPlayer) {
        args[count++] = std::string(targetName);
    }
    return TextEmoteLine{.text = fillFormat(format, std::span(args).first(count)), .senderName = senderName};
}

} // namespace ow::ui
