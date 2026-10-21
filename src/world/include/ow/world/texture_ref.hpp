#pragma once

// A held slot of the bindless texture table (TextureCache, textures.hpp). Its own header so that
// GPU-free headers (appearance.hpp) can hold one.

#include <cstdint>
#include <utility>

namespace ow::world {

class TextureCache;

// A held bindless slot: the slot keeps its image while a TextureRef to it lives. When the last one goes the
// slot idles and is freed later (TextureCache::collect). Default and fallback refs hold slot 0 and nothing.
class TextureRef {
public:
    TextureRef() = default;
    TextureRef(TextureRef&& other) noexcept
        : m_cache(std::exchange(other.m_cache, nullptr)), m_slot(std::exchange(other.m_slot, 0)) {}
    TextureRef& operator=(TextureRef&& other) noexcept;
    TextureRef(const TextureRef&) = delete;
    TextureRef& operator=(const TextureRef&) = delete;
    ~TextureRef() { reset(); }

    [[nodiscard]] std::uint32_t slot() const { return m_slot; }
    void reset();

private:
    friend class TextureCache;
    TextureRef(TextureCache* cache, std::uint32_t slot) : m_cache(cache), m_slot(slot) {}
    TextureCache* m_cache = nullptr;
    std::uint32_t m_slot = 0;
};

} // namespace ow::world
