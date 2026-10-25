#pragma once

// One line per object an SMSG_UPDATE_OBJECT stream creates (guid, type, position and a few
// type-specific fields), plus one line per later values update of exactly those fields:
// `owtool pkt objects`. The formatting lives here, taking the parsed blocks, so a test can check it
// against a capture it builds itself (tests/update_report_test.cpp).

#include "ow/net/update_object.hpp"
#include "ow/object/object_manager.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::object {

// How one watched field is written.
enum class ReportValue : std::uint8_t {
    Number,      // decimal
    Byte0,       // byte 0 of the field, decimal
    Guid,        // 0x… of the two words
    StandState,  // UNIT_FIELD_BYTES_1 byte 0, by name (docs/re/stand-state.md)
    RaceClass,   // UNIT_FIELD_BYTES_0 bytes 0/1 as race/class
    CorpseFlags, // CORPSE_FIELD_FLAGS, with "bones" when 0x1 is set
};

struct ReportField {
    std::uint16_t index;    // first 32-bit word of the field
    std::uint8_t words;     // how many words it spans (a guid takes 2)
    std::string_view label; // how the line names it
    ReportValue how;
};

// Formats the update blocks of a capture. It remembers what it saw: a later values block carries
// only a guid and field indices, so "the fields reported at creation" needs the creation.
class ObjectReport {
public:
    // The lines these blocks (one update packet's, in order) add: a `create` line per created
    // object, an `update` line per reported field a values block changes. Objects created before
    // the capture started are not in it, so their value updates add nothing.
    [[nodiscard]] std::vector<std::string> apply(std::span<const net::UpdateBlock> blocks);

private:
    struct Entry {
        Object object;                       // the values as last seen
        std::span<const ReportField> fields; // what this type reports
    };
    std::unordered_map<std::uint64_t, Entry> m_entries;
};

} // namespace ow::object
