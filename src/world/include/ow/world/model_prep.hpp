#pragma once

// The CPU half of loading a model: read its files, parse them and build the vertex arrays, with no GPU,
// so the streaming thread can do it for a tile's models and the main thread only uploads (T-0202).
// The renderers take a prepared model when the tile brings one and prepare it on the spot otherwise.

#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/world/textures.hpp"

#include <cstdint>
#include <expected>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays) GPU vertex layouts: the arrays are the stride
// floats the shaders read (m2.vert/wmo.vert), pinned by the sizeof static_asserts below.
// The vertex layout of m2.vert.
struct M2Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
    std::uint8_t bones[4];
    std::uint8_t weights[4];
};
static_assert(sizeof(M2Vertex) == 40);

// The vertex layout of wmo.vert.
struct WmoVertex {
    float pos[3];
    float normal[3];
    float uv[2];
    std::uint32_t color; // MOCV BGRA (B8G8R8A8_UNORM attribute); white when absent
};
static_assert(sizeof(WmoVertex) == 36);
// NOLINTEND(cppcoreguidelines-avoid-c-arrays)

// The cache key of an M2: its .m2 path (an .mdx/.mdl name mapped), lower-cased.
std::string m2Key(std::string_view path);

// The M2's vertices in the skin's order (skin vertex indices index it directly), as the GPU layout.
// Bone references past the skeleton are dropped (bone 0, weight 0). nullopt when the skin points
// past the model's vertices.
std::optional<std::vector<M2Vertex>> skinVertices(const formats::M2Model& m2, const formats::M2Skin& skin);

struct PreparedM2 {
    std::string key;
    formats::M2Model m2;            // with the Stand sequence's keys loaded when they live in an .anim file
    formats::M2Skin skin;           // skin 0
    std::vector<M2Vertex> vertices; // in skin order, so skin indices index it directly
    std::size_t sequence = 0;       // Stand's data sequence (or the first one)
    bool standLoaded = false;       // its keys are there
};
// Errors name the file ("X not found", "X: <parser's reason>").
std::expected<PreparedM2, std::string> prepareM2(const vfs::FileSystem& fs, std::string_view path);

struct PreparedWmoGroup {
    std::uint32_t index = 0; // the file group's index
    formats::WmoGroup group;
    std::vector<WmoVertex> vertices;
};
struct PreparedWmo {
    std::string key; // the root path, lower-cased
    formats::WmoRoot root;
    std::vector<PreparedWmoGroup> groups; // those that loaded; the others are logged and left out
};
std::expected<PreparedWmo, std::string> prepareWmo(const vfs::FileSystem& fs, std::string_view path);

// What the streaming thread prepared for one tile: the models it places and the textures they and the
// terrain show, by the keys the renderers and the TextureCache use. Each is taken once.
struct TileAssets {
    std::unordered_map<std::string, std::expected<PreparedWmo, std::string>> wmos;        // lower-case path
    std::unordered_map<std::string, std::expected<PreparedM2, std::string>> m2s;          // m2Key
    std::unordered_map<std::string, std::expected<DecodedTexture, std::string>> textures; // lower-case path

    template <typename T>
    static std::optional<T> take(std::unordered_map<std::string, T>& from, const std::string& key) {
        const auto it = from.find(key);
        if (it == from.end()) return std::nullopt;
        std::optional<T> out(std::move(it->second));
        from.erase(it);
        return out;
    }
};

// Keys the main thread has loaded, so the streaming thread does not prepare them again. A key that
// goes between the check and the tile's arrival is prepared on the spot instead: only slower.
// Keys that failed to load are kept apart and for good: the renderers do not retry them (a null model
// slot, a fallback texture slot), so a missing or broken file is not read again for every tile naming it.
class ResidentKeys {
public:
    void add(const std::string& key) {
        std::scoped_lock const lock(m_mutex);
        m_keys.insert(key);
    }
    void remove(const std::string& key) {
        std::scoped_lock const lock(m_mutex);
        m_keys.erase(key);
    }
    void fail(const std::string& key) {
        const std::scoped_lock lock(m_mutex);
        m_failed.insert(key);
    }
    [[nodiscard]] bool contains(const std::string& key) const {
        std::scoped_lock const lock(m_mutex);
        return m_keys.contains(key);
    }
    [[nodiscard]] bool failed(const std::string& key) const {
        const std::scoped_lock lock(m_mutex);
        return m_failed.contains(key);
    }

private:
    mutable std::mutex m_mutex;
    std::unordered_set<std::string> m_keys, m_failed;
};

} // namespace ow::world
