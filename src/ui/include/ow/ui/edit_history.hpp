#pragma once

// An edit box's history lines (AddHistoryLine; Up and Down, or Alt-Up and Alt-Down with ignoreArrows, bring them
// back): the client's ring of `size` slots and a cursor that is both where the next line goes and the line last
// recalled (orig: CSimpleEditBox +0x310 size, +0x314 cursor, +0x318 the slots; docs/re/ui.md "Edit box history").
// So recalling a line and then adding one writes over the recalled slot, as in the client.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui {

class EditHistory {
public:
    // historyLines=, SetHistoryLines (orig: 0x00966FD0): the ring grows with empty slots or loses its last ones;
    // the cursor stays in it. 0 keeps no lines.
    void resize(std::size_t size);
    [[nodiscard]] std::size_t size() const { return m_slots.size(); }

    // AddHistoryLine (orig: 0x00964690): the line into the cursor's slot, the cursor to the next. Nothing
    // without slots.
    void add(std::string_view line);
    // ClearHistory (orig: 0x00964720): every slot empty, the cursor at the first.
    void clear();

    // Up (orig: 0x00966670): the nearest filled slot before the cursor, going round, which becomes the cursor;
    // none when every slot is empty.
    [[nodiscard]] std::optional<std::string_view> previous();
    // Down (orig: 0x00966600): the nearest filled slot after the cursor, going round, likewise.
    [[nodiscard]] std::optional<std::string_view> next();

private:
    std::vector<std::optional<std::string>> m_slots;
    std::size_t m_cursor = 0;
};

} // namespace ow::ui
