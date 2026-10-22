// The 2d drawing helper that needs no GPU: Draw2d::pack (the renderer itself needs a device,
// tests/ui_test.cpp and glyph_atlas_test.cpp cover what a Vulkan device can create).
#include "ow/ui/draw2d.hpp"

#include <doctest/doctest.h>

TEST_CASE("draw2d: colours are packed as bytes, red lowest, channels clamped to 0..1") {
    CHECK(ow::ui::Draw2d::pack({1.0f, 1.0f, 1.0f, 1.0f}) == 0xFFFFFFFFu);
    CHECK(ow::ui::Draw2d::pack({0.0f, 0.0f, 0.0f, 0.0f}) == 0u);
    CHECK(ow::ui::Draw2d::pack({1.0f, 0.0f, 0.0f, 0.5f}) == 0x800000FFu); // 0.5 rounds to 128
    CHECK(ow::ui::Draw2d::pack({0.25f, 0.75f, 0.5f, 0.0f}) == 0x0080BF40u);
    CHECK(ow::ui::Draw2d::pack({0.0f, 0.0f, 1.0f, 1.0f}) == 0xFFFF0000u); // full blue, fully opaque
}
