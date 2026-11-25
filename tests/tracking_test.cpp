#include "ow/app/spellbook.hpp"
#include "ow/app/tracking.hpp"

#include <doctest/doctest.h>

using namespace ow::app;

TEST_CASE("tracking: static table and race mask") {
    const auto entries = trackingStaticEntries();
    REQUIRE(entries.size() == 15);
    CHECK(entries[0].type == 1);
    CHECK(entries[0].value == 4096u);
    CHECK(entries[0].token == std::string_view("MINIMAP_TRACKING_REPAIR"));
    CHECK(entries[0].texture == std::string_view("Repair"));
    CHECK(entries[13].type == 2);
    CHECK(entries[13].value == 19u);
    CHECK(entries[13].token == std::string_view("MINIMAP_TRACKING_MAILBOX"));
    CHECK(entries[14].type == 3);
    CHECK(entries[14].token == std::string_view("MINIMAP_TRACKING_TRIVIAL_QUESTS"));

    CHECK(trackingEntryVisible(entries[0], 1));
    CHECK_FALSE(trackingEntryVisible(entries[2], 1)); // poisons: rogue mask 0x10, race 1 not in it
    CHECK(trackingEntryVisible(entries[2], 4));       // race bit 1<<4 set
    CHECK(trackingEntryVisible(entries[3], 4));       // ammo mask 0x1a includes 1<<4? 0x1a=26 bits 1,3,4
}

TEST_CASE("tracking: spell detection by aura effect") {
    SpellInfo info;
    CHECK_FALSE(isTrackingSpellInfo(info));
    info.effect[0] = 6;
    info.auraName[0] = 44;
    CHECK(isTrackingSpellInfo(info));
    info.auraName[0] = 45;
    CHECK(isTrackingSpellInfo(info));
    info.auraName[0] = 151;
    CHECK(isTrackingSpellInfo(info));
    info.auraName[0] = 1;
    CHECK_FALSE(isTrackingSpellInfo(info));
    info.effect[0] = 0;
    info.effect[1] = 6;
    info.auraName[1] = 44;
    CHECK(isTrackingSpellInfo(info));
}
