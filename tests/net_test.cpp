#include "ow/core/bytes.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/crypto.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/query.hpp"
#include "ow/net/srp6.hpp"

#include <doctest/doctest.h>

#include <openssl/bn.h>

#include <memory>

using namespace ow::net;

TEST_CASE("net: SHA-1 known answer") {
    const std::string_view abc = "abc";
    const auto d = sha1({reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size()});
    const Sha1Digest expected = {
        0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e,
        0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d,
    };
    CHECK(d == expected);
}

TEST_CASE("net: ow::core::ByteReader bounds checking") {
    const std::vector<std::uint8_t> data = {1, 0, 'h', 'i', 0, 7};
    ow::core::ByteReader r(data);
    CHECK(r.get<std::uint16_t>() == 1);
    CHECK(r.cstring() == "hi");
    CHECK(r.get<std::uint8_t>() == 7);
    CHECK_FALSE(r.get<std::uint8_t>().has_value());
    CHECK_FALSE(r.ok());
}

namespace {

// Independent implementation of the server side of the exchange, as AzerothCore does it:
// v = g^x, B = (k*v + g^b) mod N, S = (A * v^u)^b mod N.
struct BnFree {
    void operator()(BIGNUM* b) const { BN_free(b); }
};
using Bn = std::unique_ptr<BIGNUM, BnFree>;
Bn le(std::span<const std::uint8_t> b) { return Bn(BN_lebin2bn(b.data(), static_cast<int>(b.size()), nullptr)); }
SrpKey toKey(const BIGNUM* n) {
    SrpKey k{};
    BN_bn2lebinpad(n, k.data(), 32);
    return k;
}

} // namespace

TEST_CASE("net: SRP6 client proof matches an independent server computation") {
    // The 3.3.5a logon server's N (big-endian hex) and g.
    BIGNUM* nRaw = nullptr;
    BN_hex2bn(&nRaw, "894B645E89E1535BBDAD5B8B290650530801B18EBFBF5E8FAB3C82872A3E9BB7");
    Bn const N(nRaw);
    SrpChallenge ch;
    ch.g = 7;
    ch.N = toKey(N.get());
    for (std::size_t i = 0; i < ch.salt.size(); ++i) {
        ch.salt[i] = static_cast<std::uint8_t>(i * 7 + 1);
    }

    const auto v = srp6Verifier("OPENWOW", "OPENWOW", ch.salt, ch.g, ch.N);
    REQUIRE(v.has_value());
    std::unique_ptr<BN_CTX, decltype(&BN_CTX_free)> const ctx(BN_CTX_new(), &BN_CTX_free);
    Bn const g(BN_new());
    Bn const k(BN_new());
    Bn const b(BN_new());
    Bn const gb(BN_new());
    Bn const kv(BN_new());
    Bn const B(BN_new());
    BN_set_word(g.get(), 7);
    BN_set_word(k.get(), 3);
    BN_set_word(b.get(), 0x1234567);
    BN_mod_exp(gb.get(), g.get(), b.get(), N.get(), ctx.get());
    auto const vBn = le(*v);
    BN_mod_mul(kv.get(), k.get(), vBn.get(), N.get(), ctx.get());
    BN_mod_add(B.get(), kv.get(), gb.get(), N.get(), ctx.get());
    ch.B = toKey(B.get());

    const std::array<std::uint8_t, 19> a = {9, 8, 7, 6, 5, 4, 3, 2, 1, 9, 8, 7, 6, 5, 4, 3, 2, 1, 1};
    auto proof = srp6ClientProof("openwow", "openwow", ch, a); // client upper-cases itself
    REQUIRE(proof.has_value());

    // Server: S = (A * v^u)^b
    const auto hAB = sha1({proof->A, ch.B});
    REQUIRE(hAB.has_value());
    const auto u = le(*hAB);
    auto const A = le(proof->A);
    Bn const vu(BN_new());
    Bn const avu(BN_new());
    Bn const S(BN_new());
    BN_mod_exp(vu.get(), vBn.get(), u.get(), N.get(), ctx.get());
    BN_mod_mul(avu.get(), A.get(), vu.get(), N.get(), ctx.get());
    BN_mod_exp(S.get(), avu.get(), b.get(), N.get(), ctx.get());
    const auto K = srp6Interleave(toKey(S.get()));
    REQUIRE(K.has_value());
    CHECK(*K == proof->K);

    // A wrong password must give a different key.
    auto wrong = srp6ClientProof("openwow", "nope", ch, a);
    REQUIRE(wrong.has_value());
    CHECK(wrong->K != proof->K);
}

TEST_CASE("net: RC4 known answer (Key/Plaintext)") {
    const std::string_view key = "Key";
    const std::string_view plain = "Plaintext";
    std::vector<std::uint8_t> data(plain.begin(), plain.end());
    Rc4 rc4({reinterpret_cast<const std::uint8_t*>(key.data()), key.size()});
    rc4.apply(data);
    const std::vector<std::uint8_t> expected = {0xBB, 0xF3, 0x16, 0xE8, 0xD9, 0x40, 0xAF, 0x0A, 0xD3};
    CHECK(data == expected);
}

TEST_CASE("net: HMAC-SHA1 known answer (RFC 2202 case 2)") {
    const std::string_view key = "Jefe";
    const std::string_view data = "what do ya want for nothing?";
    const auto mac = hmacSha1({reinterpret_cast<const std::uint8_t*>(key.data()), key.size()},
                              {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()});
    const Sha1Digest expected = {
        0xef, 0xfc, 0xdf, 0x6a, 0xe5, 0xeb, 0x2f, 0xa2, 0xd2, 0x74,
        0x16, 0xd5, 0xf1, 0x84, 0xdf, 0x9c, 0x25, 0x9a, 0x7c, 0x79,
    };
    CHECK(mac == expected);
}

TEST_CASE("net: CMSG_CHAR_CREATE layout") {
    // As owbot sent it when it created the test character Owtwo (server answered 0x2F, success).
    const std::vector<std::uint8_t> expected = {'O', 'w', 't', 'w', 'o', 0, 1, 1, 0, 0, 0, 0, 0, 0, 0};
    CHECK(ow::net::buildCharCreate({.name = "Owtwo"}) == expected);
    const auto troll = ow::net::buildCharCreate({.name = "X", .race = 8, .cls = 3, .gender = 1, .outfit = 0});
    CHECK(troll == std::vector<std::uint8_t>{'X', 0, 8, 3, 1, 0, 0, 0, 0, 0, 0});
}

TEST_CASE("net: name and creature query responses") {
    ow::core::ByteWriter w;
    writePackedGuid(w, 0x2A);
    w.put<std::uint8_t>(0)
        .cstring("Owshield")
        .cstring("")
        .put<std::uint8_t>(1)
        .put<std::uint8_t>(0)
        .put<std::uint8_t>(1);
    w.put<std::uint8_t>(0);
    const auto name = parseNameQueryResponse(w.data());
    REQUIRE(name);
    CHECK(name->guid == 0x2A);
    CHECK(name->found);
    CHECK(name->name == "Owshield");
    CHECK(name->race == 1);
    CHECK(name->cls == 1);

    ow::core::ByteWriter unknown;
    writePackedGuid(unknown, 7);
    unknown.put<std::uint8_t>(1);
    const auto missing = parseNameQueryResponse(unknown.data());
    REQUIRE(missing);
    CHECK_FALSE(missing->found);

    ow::core::ByteWriter c;
    c.put<std::uint32_t>(299).cstring("Young Wolf").cstring("").cstring("").cstring("").cstring("").cstring("");
    c.put<std::uint32_t>(0).put<std::uint32_t>(1).put<std::uint32_t>(1).put<std::uint32_t>(0);
    c.put<std::uint32_t>(0).put<std::uint32_t>(0); // kill credit: the reader stops before it
    const auto wolf = parseCreatureQueryResponse(c.data());
    REQUIRE(wolf);
    CHECK(wolf->found);
    CHECK(wolf->entry == 299);
    CHECK(wolf->name == "Young Wolf");
    CHECK(wolf->type == 1);
    CHECK(wolf->rank == 0);

    ow::core::ByteWriter none;
    none.put<std::uint32_t>(0x80000000u | 12345);
    const auto absent = parseCreatureQueryResponse(none.data());
    REQUIRE(absent);
    CHECK_FALSE(absent->found);
    CHECK(absent->entry == 12345);

    // Every truncation of a good response must be refused, not half-parsed. The reader runs out
    // silently, and dereferencing a disengaged std::optional is undefined behaviour - so this walks
    // *every* truncation point rather than the one the parser happened to check (T-0132).
    ow::core::ByteWriter full;
    full.put<std::uint32_t>(299)
        .cstring("Young Wolf")
        .cstring("")
        .cstring("")
        .cstring("")
        .cstring("")
        .cstring("")
        .put<std::uint32_t>(0x10)
        .put<std::uint32_t>(1)
        .put<std::uint32_t>(2)
        .put<std::uint32_t>(3);
    const auto bytes = full.data();
    REQUIRE(parseCreatureQueryResponse(bytes));
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        const auto parsed = parseCreatureQueryResponse(std::span<const std::uint8_t>(bytes.data(), n));
        if (!parsed) {
            continue;
        }
        CHECK_MESSAGE(!parsed->found, "a truncated response must not report a creature at ", n, " bytes");
        CHECK_MESSAGE(parsed->name.empty(), "a truncated response must not report a name at ", n, " bytes");
    }

    const std::vector<std::uint8_t> truncated = {0x10, 0, 0, 0, 'W'};
    CHECK_FALSE(parseCreatureQueryResponse(truncated));
    CHECK(buildCreatureQuery(299, 0x0102).size() == 12);
    CHECK(buildSetSelection(0).size() == 8);
}

namespace {

// One record of SMSG_CHAR_ENUM, as AzerothCore's WorldSession::BuildPlayerInfo/Player::BuildEnumData
// writes it: guid, name, race, class, gender and the five looks, level, zone, map, the position,
// guild, the two flag words, firstLogin, the pet, then all 23 equipment slots.
ow::core::ByteWriter charEnumRecord(std::uint64_t guid, std::string_view name) {
    ow::core::ByteWriter w;
    w.put(guid);
    w.cstring(name);
    w.put<std::uint8_t>(1);                         // human
    w.put<std::uint8_t>(3);                         // hunter (the pet below is its)
    w.put<std::uint8_t>(0);                         // male
    w.put<std::uint8_t>(3);                         // skin
    w.put<std::uint8_t>(5);                         // face
    w.put<std::uint8_t>(6);                         // hair style
    w.put<std::uint8_t>(7);                         // hair colour
    w.put<std::uint8_t>(8);                         // facial hair
    w.put<std::uint8_t>(60);                        // level
    w.put<std::uint32_t>(12).put<std::uint32_t>(0); // zone Elwynn, map Azeroth
    w.put(-8913.4f).put(-133.6f).put(81.75f);
    w.put<std::uint32_t>(0);                                                // no guild
    w.put<std::uint32_t>(0x00000100);                                       // flags
    w.put<std::uint32_t>(0);                                                // customize flags
    w.put<std::uint8_t>(1);                                                 // first login
    w.put<std::uint32_t>(3897).put<std::uint32_t>(9).put<std::uint32_t>(4); // the pet
    for (std::uint8_t slot = 0; slot < 23; ++slot) {
        w.put<std::uint32_t>(1000 + slot).put<std::uint8_t>(slot).put<std::uint32_t>(2000 + slot);
    }
    return w;
}

// SMSG_CHAR_ENUM: the count byte first, then that many records.
std::vector<std::uint8_t> charEnumPayload(std::size_t records) {
    ow::core::ByteWriter w;
    w.put(static_cast<std::uint8_t>(records));
    for (std::size_t i = 0; i < records; ++i) {
        w.bytes(std::move(charEnumRecord(0x2A + i, (i != 0) ? "Owtwo" : "Owshield")).data());
    }
    return std::move(w).data();
}

} // namespace

TEST_CASE("net: SMSG_CHAR_ENUM, two characters with all their equipment") {
    const auto parsed = parseCharEnum(charEnumPayload(2));
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 2);
    const auto& c = parsed->at(0);
    CHECK(c.guid == 0x2A);
    CHECK(c.name == "Owshield");
    CHECK(c.race == 1);
    CHECK(c.cls == 3);
    CHECK(c.gender == 0);
    CHECK(c.skin == 3);
    CHECK(c.face == 5);
    CHECK(c.hairStyle == 6);
    CHECK(c.hairColor == 7);
    CHECK(c.facialHair == 8);
    CHECK(c.level == 60);
    CHECK(c.zone == 12);
    CHECK(c.map == 0);
    CHECK(c.x == doctest::Approx(-8913.4f));
    CHECK(c.y == doctest::Approx(-133.6f));
    CHECK(c.z == doctest::Approx(81.75f));
    CHECK(c.guildId == 0);
    CHECK(c.flags == 0x00000100);
    CHECK(c.customizeFlags == 0);
    CHECK(c.firstLogin);
    CHECK(c.petDisplayId == 3897);
    CHECK(c.petLevel == 9);
    CHECK(c.petFamily == 4);
    REQUIRE(c.equipment.size() == 23);
    CHECK(c.equipment[0].displayId == 1000);
    CHECK(c.equipment[0].inventoryType == 0);
    CHECK(c.equipment[0].enchantAuraId == 2000);
    CHECK(c.equipment[22].displayId == 1022);
    CHECK(c.equipment[22].inventoryType == 22);
    CHECK(c.equipment[22].enchantAuraId == 2022);
    const auto& other = parsed->at(1);
    CHECK(other.guid == 0x2B);
    CHECK(other.name == "Owtwo");
}

TEST_CASE("net: SMSG_CHAR_ENUM edges: no characters, a truncated record, trailing bytes") {
    auto parsed = parseCharEnum(charEnumPayload(0));
    REQUIRE(parsed.has_value());
    CHECK(parsed->empty());

    auto full = charEnumPayload(2);
    // Every truncation of the whole payload is refused (the reader runs out; dereferencing a
    // disengaged optional is not acceptable, see T-0132).
    for (std::size_t n = 0; n < full.size(); ++n) {
        CHECK_MESSAGE(!parseCharEnum(std::span<const std::uint8_t>(full.data(), n)).has_value(),
                      "accepted a truncated SMSG_CHAR_ENUM at ", n, " bytes");
    }
    full.push_back(0xAA);
    CHECK_FALSE(parseCharEnum(full).has_value());
}

TEST_CASE("net: CMSG_NAME_QUERY is exactly the guid, as the server reads it (not packed)") {
    // AzerothCore's HandleNameQueryOpcode reads a plain uint64; our owbot writes the same.
    CHECK(buildNameQuery(0x0048) == std::vector<std::uint8_t>{0x48, 0, 0, 0, 0, 0, 0, 0});
    CHECK(buildNameQuery(0x00000000000003EB) == std::vector<std::uint8_t>{0xEB, 0x03, 0, 0, 0, 0, 0, 0});
}
