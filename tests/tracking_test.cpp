#include "ow/app/minimap_tracked.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/app/tracking.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "session_fixture.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

using namespace ow::app;

namespace {

namespace uf = ow::net::uf;

// A minimal GameWorld that answers the tracking selection a test gives it. trackedMinimapBlips reads objects off
// the Session, not the world, so the world's ObjectManager is only there to satisfy the pure virtual.
struct TrackWorld : ow::ui::GameWorld {
    explicit TrackWorld(std::optional<TrackingSelection> s) : selection(s) {}

    const ow::object::ObjectManager* objectsPtr = nullptr;
    std::optional<TrackingSelection> selection;

    [[nodiscard]] const ow::object::ObjectManager& objects() const override { return *objectsPtr; }
    [[nodiscard]] std::uint64_t player() const override { return 0; }
    [[nodiscard]] std::uint64_t target() const override { return 0; }
    [[nodiscard]] std::uint64_t focus() const override { return 0; }
    [[nodiscard]] std::uint64_t mouseover() const override { return 0; }
    [[nodiscard]] std::string_view name(const ow::object::Object&) const override { return {}; }
    [[nodiscard]] int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 3; }
    [[nodiscard]] bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    [[nodiscard]] const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
    [[nodiscard]] std::optional<TrackingSelection> trackingSelection() const override { return selection; }
};

} // namespace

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

TEST_CASE("tracking: NPC flags file a unit under ObjectIcons cell 8 (T-0531)") {
    // T-0531 live parity: Owgrpa selecting Repair in both clients showed the same three NPC GUIDs, but ours used
    // cell 7 (icon 5) where the original's visitor 0x0071ACF0 uses ESI=8 (icon 6). Pin the corrected cell.
    ow::test::SessionFixture f;
    constexpr std::uint64_t kNpc = 0x1234;
    f.create(kNpc, ow::net::ObjectTypeId::Unit,
             {{uf::UNIT_FIELD_HEALTH, 100u}, {uf::UNIT_NPC_FLAGS, 4096u}}); // 0x1000 = the Repair NPC flag

    TrackWorld world(ow::ui::GameWorld::TrackingSelection{.type = 1, .value = 4096u});
    world.objectsPtr = &f.session().objects();
    std::vector<ow::ui::MinimapBlip> blips;
    trackedMinimapBlips(f.session(), world, nullptr, blips);

    REQUIRE(blips.size() == 1);
    CHECK(blips[0].icon == 6); // cell 8 - 2; not 5 (the friendly-creature cell 7)
}
