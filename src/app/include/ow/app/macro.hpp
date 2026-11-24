#pragma once

// Running a macro (T-0195). In the client a macro's lines go one by one through the chat box's slash commands, which
// are FrameXML Lua (ChatFrame.lua's SlashCmdList, SecureCmdList): /cast is CastSpellByName, /target TargetUnit, ...
// This reads a line into the few of them we act on; the rest of chat goes to the chat box's own reader
// (net::parseChatCommand). Conditionals ("/cast [target=focus] X") are not read yet.

#include "ow/app/spellbook.hpp"
#include "ow/core/function_ref.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ow::app {

struct MacroLine {
    enum class Kind : std::uint8_t {
        Skip,        // empty, or a "#" line (#show, #showtooltip: metadata for the button, not run)
        Cast,        // /cast, /use (a spell; items are T-0194): `arg` is "Name" or "Name(Rank N)"
        Target,      // /target NAME (also /tar)
        ClearTarget, // /cleartarget (also /clear)
        StartAttack, // /startattack
        StopAttack,  // /stopattack
        Chat,        // anything the chat box takes: the line as it is
        Unsupported, // a conditional, or a slash command we don't have yet
    };
    Kind kind = Kind::Skip;
    std::string arg;
};
MacroLine parseMacroLine(std::string_view line);

// A macro's body as the client runs it: line by line, in order, each read with parseMacroLine and handed to `run`
// with its text (Hud::runMacro acts on them; T-0228).
void forEachMacroLine(std::string_view body, core::FunctionRef<void(std::string_view text, const MacroLine&)> run);

// The known spell "/cast" names: "Name" or "Name(Rank N)", by name without case. Without a rank the client casts the
// highest rank known (CastSpellByName); nullopt when none of `known` has that name (and rank).
std::optional<std::uint32_t> spellByName(std::string_view text, std::span<const std::uint32_t> known,
                                         const Spellbook& book);

} // namespace ow::app
