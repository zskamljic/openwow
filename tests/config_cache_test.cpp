// The config caches (T-0490): account data types 0 and 1 fetched, kept and sent back (docs/protocol/account-data.md
// "Config"), CVar group text as the client writes config-cache.wtf, and the saved camera.

#include "session_fixture.hpp"

#include "ow/app/saved_camera.hpp"
#include "ow/core/bytes.hpp"
#include "ow/core/cvar.hpp"
#include "ow/net/account_data.hpp"
#include "ow/net/compression.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

using namespace ow::net;

namespace {

// Owbot's config-cache.wtf as the original wrote it (WTF/Account/OPENWOW/Paradise/Owbot), less its last lines.
constexpr std::string_view kOwbot = "SET questLogCollapseFilter \"-1\"\n"
                                    "SET trackedQuests \"v\"\n"
                                    "SET cameraSavedDistance \"13.546801\"\n"
                                    "SET cameraSavedPitch \"25.049985\"\n";

std::vector<std::uint8_t> updateAccountData(std::uint64_t guid, std::uint32_t type, std::string_view text) {
    auto packed = deflateZlib(ow::core::asBytes(text), 6);
    REQUIRE(packed);
    ow::core::ByteWriter w;
    w.put(guid).put(type).put(std::uint32_t{1792700000}).put(static_cast<std::uint32_t>(text.size()));
    w.bytes(*packed);
    return std::move(w).data();
}

std::vector<std::uint8_t> times(std::uint32_t serverTime, std::uint32_t mask,
                                const std::vector<std::uint32_t>& perType) {
    ow::core::ByteWriter w;
    w.put(serverTime).put(std::uint8_t{1}).put(mask);
    for (const auto t : perType) {
        w.put(t);
    }
    return std::move(w).data();
}

} // namespace

TEST_CASE("account data: CMSG_UPDATE_ACCOUNT_DATA is type, time, size and the deflated file (0x006B9100)") {
    const auto packet = buildUpdateAccountData(account_data::kCharacterConfig, 1792700001, kOwbot);
    REQUIRE(packet);
    ow::core::ByteReader r(*packet);
    CHECK(r.getOr<std::uint32_t>(9) == 1);
    CHECK(r.getOr<std::uint32_t>(0) == 1792700001);
    CHECK(r.getOr<std::uint32_t>(0) == kOwbot.size());
    const auto rest = std::span(*packet).subspan(12);
    const auto inflated = inflateExact(rest, kOwbot.size(), 4096);
    REQUIRE(inflated);
    CHECK(std::string(inflated->begin(), inflated->end()) == kOwbot);
    // An empty file is its header alone.
    CHECK(buildUpdateAccountData(0, 5, "")->size() == 12);
}

TEST_CASE("config caches: asked for when stored, known empty when not, and sent back changed on leaving") {
    ow::test::SessionFixture f;
    auto& s = f.session();
    CHECK_FALSE(s.configCache(account_data::kGlobalConfig));
    // The account's times at login: nothing stored (types 0, 2, 4).
    f.deliver(opcode::SMSG_ACCOUNT_DATA_TIMES, times(1792700000, 0x15, {0, 0, 0}));
    REQUIRE(s.configCache(account_data::kGlobalConfig));
    CHECK(s.configCache(account_data::kGlobalConfig)->empty());
    CHECK_FALSE(s.configCache(account_data::kCharacterConfig));
    // The character's on entering the world: its config stored (types 1, 3, 5, 6, 7).
    f.deliver(opcode::SMSG_ACCOUNT_DATA_TIMES, times(1792700010, 0xEA, {1792600000, 0, 0, 0, 0}));
    const auto asked = f.sent(opcode::CMSG_REQUEST_ACCOUNT_DATA);
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] == buildRequestAccountData(account_data::kCharacterConfig));
    CHECK_FALSE(s.configCache(account_data::kCharacterConfig));
    f.deliver(opcode::SMSG_UPDATE_ACCOUNT_DATA,
              updateAccountData(ow::test::SessionFixture::kSelf, account_data::kCharacterConfig, kOwbot));
    REQUIRE(s.configCache(account_data::kCharacterConfig));
    CHECK(*s.configCache(account_data::kCharacterConfig) == kOwbot);

    // Saved unchanged: nothing to send. Saved changed: sent when its 30 s run out, or on leaving the world.
    s.saveConfigCache(account_data::kCharacterConfig, std::string(kOwbot));
    const std::string changed = "SET cameraSavedDistance \"5.550000\"\n";
    s.saveConfigCache(account_data::kGlobalConfig, changed);
    CHECK(f.sent(opcode::CMSG_UPDATE_ACCOUNT_DATA).empty());
    const auto atCharacters = s.leaveWorld();
    const auto sent = f.sent(opcode::CMSG_UPDATE_ACCOUNT_DATA);
    REQUIRE(sent.size() == 1);
    // The time is the last times packet's server time, one up per upload (0x00C7BFF0).
    CHECK(sent[0] == *buildUpdateAccountData(account_data::kGlobalConfig, 1792700010, changed));
}

TEST_CASE("cvar: groupText writes a group's CVars that are not at their default (0x00767030)") {
    ow::core::CVarRegistry reg;
    ow::core::registerWorldCVars(reg, "enUS");
    CHECK(reg.groupText(2).empty()); // all at their defaults
    CHECK(reg.loadConfigText(kOwbot) == 4);
    CHECK_FALSE(reg.dirty()); // a config cache is not Config.wtf
    // Written back as the original wrote it: the same lines in the same (registration) order.
    CHECK(reg.groupText(2) == kOwbot);
    reg.set("questLogCollapseFilter", "0"); // back to its default: left out
    CHECK(reg.groupText(2).find("questLogCollapseFilter") == std::string::npos);
    // The views: hidden, per account, with the table's defaults (0x00AD1BA8).
    CHECK(*reg.getString("cameraDistanceD") == "13.88");
    CHECK(*reg.getString("cameraPitchBarber Shop") == "10.0");
    CHECK(reg.find("cameraYawE")->saveGroup() == 1);
}

TEST_CASE("camera: the saved distance and pitch at login and back on leaving (0x005FF3E0, 0x005FF320)") {
    ow::core::CVarRegistry reg;
    ow::core::registerWorldCVars(reg, "enUS");
    ow::world::PlayerController player({0.0, 0.0, 0.0}, 0.0f);
    ow::app::applySavedCamera(reg, player); // the defaults: view B
    CHECK(player.cameraDistance() == doctest::Approx(5.55f));
    CHECK(player.cameraPitch() == doctest::Approx(-10.0f * std::numbers::pi_v<float> / 180.0f));
    reg.loadConfigText("SET cameraSavedDistance \"80\"\nSET cameraSavedPitch \"25.049985\"\n");
    ow::app::applySavedCamera(reg, player);
    CHECK(player.cameraDistance() == doctest::Approx(50.0f)); // held to 50 (0x00A1E2FC)
    player.setCameraDistance(13.546801f);
    ow::app::saveCamera(reg, player);
    CHECK(*reg.getString("cameraSavedDistance") == "13.546801");
    CHECK(*reg.getString("cameraSavedPitch") == "25.049986"); // through the radians and back
}
