#include "ow/net/srp6.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/strings.hpp"

#include <openssl/bn.h>

#include <algorithm>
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

// x = H(s | H(USER ":" PASS))
std::expected<Bn, std::string> computeX(std::string_view username, std::string_view password, const SrpKey& salt) {
    const auto credentials = core::toUpperAscii(username) + ":" + core::toUpperAscii(password);
    auto inner = sha1(core::asBytes(credentials));
    if (!inner) {
        return std::unexpected(inner.error());
    }
    auto x = sha1({salt, *inner});
    if (!x) {
        return std::unexpected(x.error());
    }
    return fromLe(*x);
}

} // namespace

std::expected<SessionKey, std::string> srp6Interleave(const SrpKey& S) {
    // Skip leading zero bytes (in little-endian order), keeping an even count.
    std::size_t p = 0;
    while (p < S.size() && S[p] == 0) {
        ++p;
    }
    if ((p & 1) != 0) {
        ++p;
    }
    p /= 2;

    std::array<std::uint8_t, 16> even{};
    std::array<std::uint8_t, 16> odd{};
    for (std::size_t i = 0; i < 16; ++i) {
        even[i] = S[2 * i];
        odd[i] = S[2 * i + 1];
    }
    auto h0 = sha1(std::span(even).subspan(p));
    if (!h0) {
        return std::unexpected(h0.error());
    }
    auto h1 = sha1(std::span(odd).subspan(p));
    if (!h1) {
        return std::unexpected(h1.error());
    }

    SessionKey K{};
    for (std::size_t i = 0; i < 20; ++i) {
        K[2 * i] = (*h0)[i];
        K[2 * i + 1] = (*h1)[i];
    }
    return K;
}

std::expected<SrpProof, std::string> srp6ClientProof(std::string_view username, std::string_view password,
                                                     const SrpChallenge& challenge) {
    std::array<std::uint8_t, 19> a{};
    if (auto r = randomBytes(a); !r) {
        return std::unexpected(r.error());
    }
    return srp6ClientProof(username, password, challenge, a);
}

std::expected<SrpProof, std::string> srp6ClientProof(std::string_view username, std::string_view password,
                                                     const SrpChallenge& challenge,
                                                     std::span<const std::uint8_t> privateA) {
    BnCtx const ctx(BN_CTX_new());
    auto const N = fromLe(challenge.N);
    auto const B = fromLe(challenge.B);
    auto const g = bnNew();
    auto const k = bnNew();
    BN_set_word(g.get(), challenge.g);
    BN_set_word(k.get(), 3);

    auto const bModN = bnNew();
    BN_nnmod(bModN.get(), B.get(), N.get(), ctx.get());
    if (BN_is_zero(bModN.get()) != 0) {
        return std::unexpected("invalid server public key (B mod N == 0)");
    }

    auto const a = fromLe(privateA);
    auto const A = bnNew();
    BN_mod_exp(A.get(), g.get(), a.get(), N.get(), ctx.get());

    SrpProof proof;
    proof.A = toLe32(A.get());

    // u = H(A | B)
    auto hAB = sha1({proof.A, challenge.B});
    if (!hAB) {
        return std::unexpected(hAB.error());
    }
    auto const u = fromLe(*hAB);
    auto x = computeX(username, password, challenge.salt);
    if (!x) {
        return std::unexpected(x.error());
    }

    // S = (B - k * g^x) ^ (a + u * x) mod N
    auto const gx = bnNew();
    auto const kgx = bnNew();
    auto const base = bnNew();
    auto const ux = bnNew();
    auto const exponent = bnNew();
    auto const S = bnNew();
    BN_mod_exp(gx.get(), g.get(), x->get(), N.get(), ctx.get());
    BN_mod_mul(kgx.get(), k.get(), gx.get(), N.get(), ctx.get());
    BN_mod_sub(base.get(), B.get(), kgx.get(), N.get(), ctx.get());
    BN_mul(ux.get(), u.get(), x->get(), ctx.get());
    BN_add(exponent.get(), a.get(), ux.get());
    BN_mod_exp(S.get(), base.get(), exponent.get(), N.get(), ctx.get());

    auto K = srp6Interleave(toLe32(S.get()));
    if (!K) {
        return std::unexpected(K.error());
    }
    proof.K = *K;

    // M1 = H(H(N) xor H(g) | H(USER) | s | A | B | K)
    auto hN = sha1(challenge.N);
    if (!hN) {
        return std::unexpected(hN.error());
    }
    const std::uint8_t gByte = challenge.g;
    auto hg = sha1(std::span(&gByte, 1));
    if (!hg) {
        return std::unexpected(hg.error());
    }
    Sha1Digest nXorG{};
    for (std::size_t i = 0; i < nXorG.size(); ++i) {
        nXorG[i] = (*hN)[i] ^ (*hg)[i];
    }
    auto hUser = sha1(core::asBytes(core::toUpperAscii(username)));
    if (!hUser) {
        return std::unexpected(hUser.error());
    }
    auto m1 = sha1({nXorG, *hUser, challenge.salt, proof.A, challenge.B, proof.K});
    if (!m1) {
        return std::unexpected(m1.error());
    }
    proof.M1 = *m1;

    // M2 = H(A | M1 | K)
    auto m2 = sha1({proof.A, proof.M1, proof.K});
    if (!m2) {
        return std::unexpected(m2.error());
    }
    proof.expectedM2 = *m2;
    return proof;
}

std::expected<SrpKey, std::string> srp6Verifier(std::string_view username, std::string_view password,
                                                const SrpKey& salt, std::uint8_t g, const SrpKey& N) {
    BnCtx const ctx(BN_CTX_new());
    auto x = computeX(username, password, salt);
    if (!x) {
        return std::unexpected(x.error());
    }
    auto const gBn = bnNew();
    auto const v = bnNew();
    BN_set_word(gBn.get(), g);
    auto const n = fromLe(N);
    BN_mod_exp(v.get(), gBn.get(), x->get(), n.get(), ctx.get());
    return toLe32(v.get());
}

} // namespace ow::net
