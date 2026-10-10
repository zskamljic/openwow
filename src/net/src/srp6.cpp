#include "ow/net/srp6.hpp"

#include <openssl/bn.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>

namespace ow::net {
namespace {

struct BnFree {
    void operator()(BIGNUM* b) const { BN_clear_free(b); }
};
struct BnCtxFree {
    void operator()(BN_CTX* c) const { BN_CTX_free(c); }
};
using Bn = std::unique_ptr<BIGNUM, BnFree>;
using BnCtx = std::unique_ptr<BN_CTX, BnCtxFree>;

Bn bnNew() { return Bn(BN_new()); }

Bn fromLe(std::span<const std::uint8_t> bytes) {
    return Bn(BN_lebin2bn(bytes.data(), static_cast<int>(bytes.size()), nullptr));
}

SrpKey toLe32(const BIGNUM* n) {
    SrpKey out{};
    BN_bn2lebinpad(n, out.data(), static_cast<int>(out.size()));
    return out;
}

std::string upper(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

std::span<const std::uint8_t> bytesOf(std::string_view s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

// x = H(s | H(USER ":" PASS))
Bn computeX(std::string_view username, std::string_view password, const SrpKey& salt) {
    const auto credentials = upper(username) + ":" + upper(password);
    const auto inner = sha1(bytesOf(credentials));
    const auto x = sha1({salt, inner});
    return fromLe(x);
}

} // namespace

SessionKey srp6Interleave(const SrpKey& S) {
    // Skip leading zero bytes (in little-endian order), keeping an even count.
    std::size_t p = 0;
    while (p < S.size() && S[p] == 0) ++p;
    if (p & 1) ++p;
    p /= 2;

    std::array<std::uint8_t, 16> even{}, odd{};
    for (std::size_t i = 0; i < 16; ++i) {
        even[i] = S[2 * i];
        odd[i] = S[2 * i + 1];
    }
    const auto h0 = sha1(std::span(even).subspan(p));
    const auto h1 = sha1(std::span(odd).subspan(p));

    SessionKey K{};
    for (std::size_t i = 0; i < 20; ++i) {
        K[2 * i] = h0[i];
        K[2 * i + 1] = h1[i];
    }
    return K;
}

std::expected<SrpProof, std::string> srp6ClientProof(std::string_view username, std::string_view password,
                                                     const SrpChallenge& challenge) {
    std::array<std::uint8_t, 19> a{};
    randomBytes(a);
    return srp6ClientProof(username, password, challenge, a);
}

std::expected<SrpProof, std::string> srp6ClientProof(std::string_view username, std::string_view password,
                                                     const SrpChallenge& challenge,
                                                     std::span<const std::uint8_t> privateA) {
    BnCtx ctx(BN_CTX_new());
    auto N = fromLe(challenge.N);
    auto B = fromLe(challenge.B);
    auto g = bnNew();
    auto k = bnNew();
    BN_set_word(g.get(), challenge.g);
    BN_set_word(k.get(), 3);

    auto bModN = bnNew();
    BN_nnmod(bModN.get(), B.get(), N.get(), ctx.get());
    if (BN_is_zero(bModN.get())) return std::unexpected("invalid server public key (B mod N == 0)");

    auto a = fromLe(privateA);
    auto A = bnNew();
    BN_mod_exp(A.get(), g.get(), a.get(), N.get(), ctx.get());

    SrpProof proof;
    proof.A = toLe32(A.get());

    // u = H(A | B)
    auto u = fromLe(sha1({proof.A, challenge.B}));
    auto x = computeX(username, password, challenge.salt);

    // S = (B - k * g^x) ^ (a + u * x) mod N
    auto gx = bnNew(), kgx = bnNew(), base = bnNew(), ux = bnNew(), exponent = bnNew(), S = bnNew();
    BN_mod_exp(gx.get(), g.get(), x.get(), N.get(), ctx.get());
    BN_mod_mul(kgx.get(), k.get(), gx.get(), N.get(), ctx.get());
    BN_mod_sub(base.get(), B.get(), kgx.get(), N.get(), ctx.get());
    BN_mul(ux.get(), u.get(), x.get(), ctx.get());
    BN_add(exponent.get(), a.get(), ux.get());
    BN_mod_exp(S.get(), base.get(), exponent.get(), N.get(), ctx.get());

    proof.K = srp6Interleave(toLe32(S.get()));

    // M1 = H(H(N) xor H(g) | H(USER) | s | A | B | K)
    const auto hN = sha1(challenge.N);
    const std::uint8_t gByte = challenge.g;
    const auto hg = sha1(std::span(&gByte, 1));
    Sha1Digest nXorG{};
    for (std::size_t i = 0; i < nXorG.size(); ++i) nXorG[i] = hN[i] ^ hg[i];
    const auto hUser = sha1(bytesOf(upper(username)));
    proof.M1 = sha1({nXorG, hUser, challenge.salt, proof.A, challenge.B, proof.K});

    // M2 = H(A | M1 | K)
    proof.expectedM2 = sha1({proof.A, proof.M1, proof.K});
    return proof;
}

SrpKey srp6Verifier(std::string_view username, std::string_view password, const SrpKey& salt, std::uint8_t g,
                    const SrpKey& N) {
    BnCtx ctx(BN_CTX_new());
    auto x = computeX(username, password, salt);
    auto gBn = bnNew(), v = bnNew();
    BN_set_word(gBn.get(), g);
    auto n = fromLe(N);
    BN_mod_exp(v.get(), gBn.get(), x.get(), n.get(), ctx.get());
    return toLe32(v.get());
}

} // namespace ow::net
