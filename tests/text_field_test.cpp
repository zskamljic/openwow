// The glue screens' text fields (T-0117): editing state only, so it is testable without a GPU.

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

TEST_CASE("text field: a masked field shows one star per byte") {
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
