#include "test_env.hpp"

#include "ow/app/aura_fades.hpp"
#include "ow/app/spell_visuals.hpp"
#include "ow/client/spells.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <flat_map>
#include <unordered_map>

using ow::app::AuraFades;
using ow::app::KitUnitAlpha;
using ow::app::ObjectFade;
using ow::app::SpellKitData;
using ow::app::SpellVisualData;
using ow::app::VisualCatalog;

namespace {

class FakeCatalog final : public VisualCatalog {
public:
    std::unordered_map<std::uint32_t, SpellVisualData> visuals; // by spell id
    std::unordered_map<std::uint32_t, SpellKitData> kits;       // by kit id

    const SpellVisualData* visualOf(std::uint32_t spellId) override {
        const auto it = visuals.find(spellId);
        return it == visuals.end() ? nullptr : &it->second;
    }
    const SpellKitData* kitOf(std::uint32_t kitId) override {
        const auto it = kits.find(kitId);
        return it == kits.end() ? nullptr : &it->second;
    }
    // A spell whose state kit (id = spell id + 1000) sets the unit's alpha.
    void addAlphaSpell(std::uint32_t spellId, float alpha, std::int32_t fadeMs = 0, std::uint8_t visionMask = 0) {
        auto& visual = visuals[spellId];
        visual.stateKit = spellId + 1000;
        visual.auraVisionMask = visionMask;
        kits[spellId + 1000].unitAlpha = KitUnitAlpha{.alpha = alpha, .fadeMs = fadeMs};
    }
};

using Slots = std::flat_map<std::uint8_t, ow::client::Aura>;

void put(Slots& slots, std::uint8_t slot, std::uint32_t spellId) {
    slots.insert_or_assign(slot, ow::client::Aura{.slot = {.slot = slot, .spellId = spellId}});
}

constexpr std::uint64_t kUnit = 0x3EC;

} // namespace

TEST_CASE("aura fades: the object fade byte") {
    ObjectFade f;
    CHECK(f.step(0) == 0); // the constructor's (0x00745E60)
    f.fadeTo(1.0f, 0, 0);
    CHECK(f.step(0) == 255);
    f.fadeTo(0.5f, 1000, 100); // round(0.5 * 255) = 128, linear from 255 over 1000 ms
    CHECK(f.step(100) == 255);
    CHECK(f.step(600) == 192);  // 255 + (128 - 255) * 500 / 1000 = 255 - 63 (int division toward 0)
    CHECK(f.step(1099) == 129); // 255 - 127 * 999 / 1000 = 255 - 126
    CHECK(f.step(1100) == 128); // time is up: the target
    CHECK(f.step(5000) == 128);
    f.fadeTo(1.0f, 0, 5000); // 0 ms: at once
    CHECK(f.step(5000) == 255);
    f.fadeTo(0.0f, -5, 6000); // below 0: at the next step
    CHECK(f.step(6000) == 0);
}

TEST_CASE("aura fades: a state kit's alpha, newest first, gone with its aura") {
    FakeCatalog catalog;
    catalog.addAlphaSpell(44856, 0.5f); // kit 3450's: alpha 0.5, no fade of its own (1000 ms)
    catalog.addAlphaSpell(100, 0.2f, 200);
    AuraFades fades;
    fades.display(kUnit, 49, 1.0f, 0, false);
    CHECK(fades.alpha(kUnit, 0) == doctest::Approx(1.0f));

    Slots slots;
    put(slots, 1, 44856);
    fades.auraUpdate(kUnit, &slots, catalog, 0, 1000);
    CHECK(fades.alpha(kUnit, 1500) == doctest::Approx(192.0f / 255.0f));
    CHECK(fades.alpha(kUnit, 2000) == doctest::Approx(128.0f / 255.0f));

    // A second aura's node goes in front: its alpha and fade win (0x006F76C0 pushes at the head).
    put(slots, 2, 100);
    fades.auraUpdate(kUnit, &slots, catalog, 0, 3000);
    CHECK(fades.alpha(kUnit, 3200) == doctest::Approx(51.0f / 255.0f)); // round(0.2 * 255)

    // The newer one going leaves the older one's (over the default second).
    slots.erase(2);
    fades.auraUpdate(kUnit, &slots, catalog, 0, 4000);
    CHECK(fades.alpha(kUnit, 5000) == doctest::Approx(128.0f / 255.0f));

    // An update that leaves the slot alone does not play the kit again.
    fades.auraUpdate(kUnit, &slots, catalog, 0, 6000);
    CHECK(fades.alpha(kUnit, 6000) == doctest::Approx(128.0f / 255.0f));

    // All gone (an empty SMSG_AURA_UPDATE_ALL).
    fades.auraUpdate(kUnit, nullptr, catalog, 0, 7000);
    CHECK(fades.alpha(kUnit, 8000) == doctest::Approx(1.0f));
}

TEST_CASE("aura fades: the state kits started and stopped, for the spell visuals") {
    FakeCatalog catalog;
    catalog.addAlphaSpell(44856, 0.5f);
    AuraFades fades;
    Slots slots;
    put(slots, 1, 44856);
    fades.auraUpdate(kUnit, &slots, catalog, 0, 0);
    auto events = fades.takeKitEvents();
    REQUIRE_EQ(events.size(), 1ul);
    CHECK(events[0].applied);
    CHECK_EQ(events[0].spellId, 44856u);
    fades.auraUpdate(kUnit, &slots, catalog, 0, 10); // unchanged: nothing
    CHECK(fades.takeKitEvents().empty());
    fades.auraUpdate(kUnit, nullptr, catalog, 0, 20);
    events = fades.takeKitEvents();
    REQUIRE_EQ(events.size(), 1ul);
    CHECK_FALSE(events[0].applied);
}

TEST_CASE("aura fades: CharProc 15's timed fade and its way back (0x0071A940, 0x0073DAB0)") {
    AuraFades fades;
    fades.display(kUnit, 49, 1.0f, 0, false);
    // round(1.0 x 0.4) = 0: transparent over 500 ms, held 1000 ms, back to the display's over 500 ms.
    fades.timedFade(kUnit, 0.4f, 500, 1000, 500, 1000);
    CHECK(fades.alpha(kUnit, 1250) == doctest::Approx(128.0f / 255.0f));
    CHECK(fades.alpha(kUnit, 2000) == doctest::Approx(0.0f));
    CHECK(fades.alpha(kUnit, 2500) == doctest::Approx(0.0f)); // the way back starts here
    CHECK(fades.alpha(kUnit, 3000) == doctest::Approx(1.0f));
}

TEST_CASE("aura fades: the display's opacity") {
    FakeCatalog catalog;
    catalog.addAlphaSpell(44856, 0.5f);
    AuraFades fades;
    CHECK(fades.alpha(kUnit, 0) == doctest::Approx(1.0f)); // never seen
    // Seen the first time without the fade in: its opacity at once (CreatureDisplayInfo alpha 153 = 0.6).
    CHECK(fades.newDisplay(kUnit, 7));
    fades.display(kUnit, 7, 153.0f * (1.0f / 255.0f), 0, false);
    CHECK_FALSE(fades.newDisplay(kUnit, 7));
    CHECK(fades.alpha(kUnit, 0) == doctest::Approx(153.0f / 255.0f));
    // The opacity times the kit's alpha: float(0.6 * 0.5) * 255 = 76.5000030, stored as a float 76.5 (0x00744037
    // FMUL, FSTP float) and rounded to even: 76.
    Slots slots;
    put(slots, 0, 44856);
    fades.auraUpdate(kUnit, &slots, catalog, 0, 100);
    CHECK(fades.alpha(kUnit, 1100) == doctest::Approx(76.0f / 255.0f));
    // A new display fades to its opacity over the default second.
    fades.display(kUnit, 8, 1.0f, 2000);
    CHECK(fades.alpha(kUnit, 3000) == doctest::Approx(128.0f / 255.0f));
}

TEST_CASE("aura fades: what plays no alpha") {
    FakeCatalog catalog;
    catalog.addAlphaSpell(1, 0.5f, 0, 0x40); // needs the invisibility vision (0x007FE3E0)
    catalog.addAlphaSpell(2, 1.5f);          // outside (0, 1]: no node, and the slot's earlier one is dropped
    catalog.addAlphaSpell(3, 0.0f);
    catalog.visuals[4] = SpellVisualData{}; // no state kit
    AuraFades fades;
    fades.display(kUnit, 49, 1.0f, 0, false);
    Slots slots;
    put(slots, 0, 1);
    put(slots, 1, 2);
    put(slots, 2, 3);
    put(slots, 3, 4);
    put(slots, 4, 5); // a spell without a visual
    fades.auraUpdate(kUnit, &slots, catalog, 0, 0);
    CHECK(fades.alpha(kUnit, 2000) == doctest::Approx(1.0f));
    // With the vision, the held-back aura plays on the next update.
    fades.auraUpdate(kUnit, &slots, catalog, 0x40, 3000);
    CHECK(fades.alpha(kUnit, 4000) == doctest::Approx(128.0f / 255.0f));
    // forget: the unit starts over.
    fades.forget(kUnit);
    CHECK(fades.alpha(kUnit, 4000) == doctest::Approx(1.0f));
}

TEST_CASE("aura fades: the invisibility kit from the DBCs" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    ow::app::DbVisualCatalog catalog(db);
    // Spell 44856 (Bash'ir Phasing Device): SpellVisual 7964, state kit 3450 = CharProc 14, CharParamZero 0.5,
    // CharParamTwo 0; no aura vision needed (RequiredAuraVision 0, effects apply auras 261 and 260).
    const auto* visual = catalog.visualOf(44856);
    REQUIRE(visual != nullptr);
    CHECK(visual->stateKit == 3450);
    CHECK(visual->auraVisionMask == 0);
    const auto* kit = catalog.kitOf(3450);
    REQUIRE(kit != nullptr);
    REQUIRE(kit->unitAlpha.has_value());
    CHECK(kit->unitAlpha->alpha == doctest::Approx(0.5f));
    CHECK(kit->unitAlpha->fadeMs == 0);
}

// T-0420: CGObject_C_PostInit (0x00744A50) fades a new object in from the constructor's 0 over 1000 ms; the camera's
// byte (CGUnit_C_SetCameraFadeAlpha 0x00737390, +0xCB) multiplies the fade byte (0x0071AC30: x 1/65025).
TEST_CASE("aura fades: a new unit fades in, and the camera's byte scales it") {
    AuraFades fades;
    fades.display(kUnit, 49, 1.0f, 1000);
    CHECK(fades.alpha(kUnit, 1000) == doctest::Approx(0.0f));
    CHECK(fades.alpha(kUnit, 1500) == doctest::Approx(127.0f / 255.0f)); // 0 + 255 * 500 / 1000, toward 0
    CHECK(fades.alpha(kUnit, 2000) == doctest::Approx(1.0f));
    // A display at 0.6: from 0 to round(0.6 * 255) = 153.
    fades.display(kUnit + 1, 7, 153.0f * (1.0f / 255.0f), 0);
    CHECK(fades.alpha(kUnit + 1, 250) == doctest::Approx(38.0f / 255.0f)); // 153 * 250 / 1000
    CHECK(fades.alpha(kUnit + 1, 1000) == doctest::Approx(153.0f / 255.0f));
    // Leaving and coming back fades in again.
    fades.forget(kUnit);
    fades.display(kUnit, 49, 1.0f, 5000);
    CHECK(fades.alpha(kUnit, 5000) == doctest::Approx(0.0f));

    fades.setCameraFade(kUnit, 128);
    CHECK(fades.alpha(kUnit, 6000) == doctest::Approx(128.0f * 255.0f / 65025.0f));
    fades.setCameraFade(kUnit, 0);
    CHECK(fades.alpha(kUnit, 6000) == doctest::Approx(0.0f));
}
