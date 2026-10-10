#include "ow/net/byte_buffer.hpp"
#include "ow/net/crypto.hpp"
#include "ow/net/srp6.hpp"

#include <doctest/doctest.h>

#include <openssl/bn.h>

#include <memory>

using namespace ow::net;

TEST_CASE("net: SHA-1 known answer") {
    const std::string_view abc = "abc";
    const auto d = sha1({reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size()});
    const Sha1Digest expected = {0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e,
                                 0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
    CHECK(d == expected);
}

TEST_CASE("net: ByteReader bounds checking") {
    const std::vector<std::uint8_t> data = {1, 0, 'h', 'i', 0, 7};
    ByteReader r(data);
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
    Bn N(nRaw);
    SrpChallenge ch;
    ch.g = 7;
    ch.N = toKey(N.get());
    for (std::size_t i = 0; i < ch.salt.size(); ++i) ch.salt[i] = static_cast<std::uint8_t>(i * 7 + 1);

    const auto v = srp6Verifier("OPENWOW", "OPENWOW", ch.salt, ch.g, ch.N);
    std::unique_ptr<BN_CTX, decltype(&BN_CTX_free)> ctx(BN_CTX_new(), &BN_CTX_free);
    Bn g(BN_new()), k(BN_new()), b(BN_new()), gb(BN_new()), kv(BN_new()), B(BN_new());
    BN_set_word(g.get(), 7);
    BN_set_word(k.get(), 3);
    BN_set_word(b.get(), 0x1234567);
    BN_mod_exp(gb.get(), g.get(), b.get(), N.get(), ctx.get());
    auto vBn = le(v);
    BN_mod_mul(kv.get(), k.get(), vBn.get(), N.get(), ctx.get());
    BN_mod_add(B.get(), kv.get(), gb.get(), N.get(), ctx.get());
    ch.B = toKey(B.get());

    const std::array<std::uint8_t, 19> a = {9, 8, 7, 6, 5, 4, 3, 2, 1, 9, 8, 7, 6, 5, 4, 3, 2, 1, 1};
    auto proof = srp6ClientProof("openwow", "openwow", ch, a); // client upper-cases itself
    REQUIRE(proof.has_value());

    // Server: S = (A * v^u)^b
    const auto u = le(sha1({proof->A, ch.B}));
    auto A = le(proof->A);
    Bn vu(BN_new()), avu(BN_new()), S(BN_new());
    BN_mod_exp(vu.get(), vBn.get(), u.get(), N.get(), ctx.get());
    BN_mod_mul(avu.get(), A.get(), vu.get(), N.get(), ctx.get());
    BN_mod_exp(S.get(), avu.get(), b.get(), N.get(), ctx.get());
    CHECK(srp6Interleave(toKey(S.get())) == proof->K);

    // A wrong password must give a different key.
    auto wrong = srp6ClientProof("openwow", "nope", ch, a);
    REQUIRE(wrong.has_value());
    CHECK(wrong->K != proof->K);
}
