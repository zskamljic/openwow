// The glue screens' and the chat line's text fields (T-0117, T-0139): editing state only, so it is
// testable without a GPU.

#include "ow/ui/text_field.hpp"

#include <doctest/doctest.h>

#include <string>

using ow::ui::TextField;

TEST_CASE("text field: insert, backspace, clear") {
    TextField field;
    field.insert("openwow");
    CHECK(field.text() == "openwow");
    CHECK_FALSE(field.empty());
    field.backspace();
    CHECK(field.text() == "openwo");
    field.clear();
    CHECK(field.empty());
    field.backspace(); // nothing to remove: stays empty
    CHECK(field.empty());
}

TEST_CASE("text field: control bytes are the screen's, not the field's") {
    TextField field;
    field.insert(std::string("ab\tc\nd\x7f", 7));
    CHECK(field.text() == "abcd");
}

TEST_CASE("text field: maxLength is a byte budget") {
    TextField field(4);
    field.insert("openwow");
    CHECK(field.text() == "open");
    field.insert("xyz"); // already full: nothing is appended
    CHECK(field.text() == "open");
    field.setText("abcdef");
    CHECK(field.text() == "abcd");
    CHECK(field.maxLength() == 4);
}

TEST_CASE("text field: a masked field shows one star per character") {
    TextField password(64, true);
    CHECK(password.masked());
    password.insert("hunter2");
    CHECK(password.text() == "hunter2");
    CHECK(password.display() == "*******");
    password.backspace();
    CHECK(password.display() == "******");

    TextField plain;
    plain.insert("openwow");
    CHECK(plain.display() == "openwow");
}

// "é" is two bytes (C3 A9), "€" three (E2 82 AC): each edit keeps them whole (T-0139).
TEST_CASE("text field: UTF-8 code points stay whole") {
    TextField field;
    field.insert("caf\xC3\xA9");
    field.backspace(); // the whole "é", not its second byte
    CHECK(field.text() == "caf");

    TextField small(4);
    small.insert("ab\xE2\x82\xAC"); // "ab€" is 5 bytes: the euro does not fit and is not cut
    CHECK(small.text() == "ab");
    small.insert("\xC3\xA9"); // two bytes do fit
    CHECK(small.text() == "ab\xC3\xA9");
    small.setText("a\xE2\x82\xAC\xC3\xA9"); // clamped before the "é" that would straddle byte 4
    CHECK(small.text() == "a\xE2\x82\xAC");

    TextField password(64, true);
    password.insert("p\xC3\xA4ss");
    CHECK(password.display() == "****");
}
