// An edit box's history ring (ow::ui::EditHistory; orig: CSimpleEditBox +0x310..+0x318, 0x00964690, 0x00966670,
// 0x00966600, 0x00966FD0).
#include "ow/ui/edit_history.hpp"

#include <doctest/doctest.h>

#include <optional>
#include <string_view>

// NOLINTBEGIN(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers the cases at start-up

TEST_CASE("edit history: a ring of slots with one cursor") {
    using L = std::optional<std::string_view>;
    ow::ui::EditHistory history;
    history.add("ignored"); // no slots yet
    CHECK(history.previous() == std::nullopt);

    history.resize(3);
    CHECK(history.previous() == std::nullopt); // all empty
    history.add("a");
    history.add("b");
    CHECK(history.previous() == L{"b"});
    CHECK(history.previous() == L{"a"});
    CHECK(history.previous() == L{"b"}); // the empty slot is skipped going round
    CHECK(history.next() == L{"a"});
    // The cursor is on "a": a new line goes into its slot, as in the client.
    history.add("c");
    CHECK(history.previous() == L{"c"});
    CHECK(history.next() == L{"b"});

    history.add("d"); // over "b"; the cursor moves to the third slot
    history.add("e");
    history.add("f"); // the ring is full: "f" replaces the oldest
    CHECK(history.previous() == L{"f"});
    CHECK(history.previous() == L{"e"});
    CHECK(history.previous() == L{"d"});
}

TEST_CASE("edit history: an empty line is a line; resize keeps the cursor inside") {
    using L = std::optional<std::string_view>;
    ow::ui::EditHistory history;
    history.resize(4);
    history.add("");
    CHECK(history.previous() == L{""});

    history.add("x");
    history.add("y");
    history.add("z"); // cursor at the last slot
    history.resize(2);
    CHECK(history.size() == 2);
    CHECK(history.previous() == L{"x"}); // "x" went over the recalled "" in slot 0
    history.clear();
    CHECK(history.next() == std::nullopt);
}

// NOLINTEND(bugprone-throwing-static-initialization,cert-err58-cpp)
