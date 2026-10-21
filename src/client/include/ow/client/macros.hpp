#pragma once

// The player's macros, as the client keeps them in macros-cache.txt and the server as account data (type 4 for the
// account's, 5 for the character's). orig: the writer 0x005668F0 - per macro `MACRO <id> "<name>" <icon>`, its body
// one line at a time, then `END`, each line ending in CR LF. An action bar slot of type 0x40 holds the macro's id.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ow::client {

struct Macro {
    std::uint32_t id = 0;
    std::string name;
    std::string icon; // an Interface\Icons texture name without the path ("INV_Misc_QuestionMark")
    std::string body; // its lines, joined with '\n'
};

// Reads a macros-cache file; a malformed MACRO line is skipped with the lines up to its END.
std::vector<Macro> parseMacros(std::string_view text);

} // namespace ow::client
