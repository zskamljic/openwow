#include "ow/net/crypto.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <algorithm>
#include <memory>
#include <string>

namespace ow::net {
namespace {

struct MdCtxFree {
    void operator()(EVP_MD_CTX* c) const { EVP_MD_CTX_free(c); }
};

} // namespace

std::expected<Sha1Digest, std::string> sha1(std::initializer_list<std::span<const std::uint8_t>> parts) {
    std::unique_ptr<EVP_MD_CTX, MdCtxFree> const ctx(EVP_MD_CTX_new());
    Sha1Digest out{};
    unsigned int len = 0;
    if (!ctx) {
        return std::unexpected("SHA1: EVP_MD_CTX_new failed");
    }
    if (EVP_DigestInit_ex(ctx.get(), EVP_sha1(), nullptr) == 0) {
        return std::unexpected("SHA1: init failed");
    }
    for (auto const part : parts) {
        EVP_DigestUpdate(ctx.get(), part.data(), part.size());
    }
    EVP_DigestFinal_ex(ctx.get(), out.data(), &len);
    return out;
}

std::expected<Sha1Digest, std::string> hmacSha1(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data) {
    Sha1Digest out{};
    unsigned int len = 0;
    if (HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &len) ==
        nullptr) {
        return std::unexpected("HMAC-SHA1 failed");
    }
    return out;
}

Rc4::Rc4(std::span<const std::uint8_t> key) {
    for (std::size_t i = 0; i < 256; ++i) {
        m_s[i] = static_cast<std::uint8_t>(i);
    }
    std::uint8_t j = 0;
    for (std::size_t i = 0; i < 256; ++i) {
        j = static_cast<std::uint8_t>(j + m_s[i] + key[i % key.size()]);
        std::swap(m_s[i], m_s[j]);
    }
}

void Rc4::apply(std::span<std::uint8_t> data) {
    for (auto& b : data) {
        m_i = static_cast<std::uint8_t>(m_i + 1);
        m_j = static_cast<std::uint8_t>(m_j + m_s[m_i]);
        std::swap(m_s[m_i], m_s[m_j]);
        b ^= m_s[static_cast<std::uint8_t>(m_s[m_i] + m_s[m_j])];
    }
}

void Rc4::discard(std::size_t n) {
    std::array<std::uint8_t, 256> scratch{};
    while (n > 0) {
        const auto chunk = std::min(n, scratch.size());
        apply(std::span(scratch).first(chunk));
        n -= chunk;
    }
}

std::expected<void, std::string> randomBytes(std::span<std::uint8_t> out) {
    if (RAND_bytes(out.data(), static_cast<int>(out.size())) != 1) {
        return std::unexpected("RAND_bytes failed");
    }
    return {};
}

} // namespace ow::net
